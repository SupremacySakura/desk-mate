use crate::ConfigV2;
use std::io;
use std::path::PathBuf;
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

const RETRY_DELAY: Duration = Duration::from_secs(1);

#[derive(Default)]
struct PendingConfig {
    latest: Option<ConfigV2>,
    closing: bool,
}

#[derive(Default)]
struct ConfigWriteQueue {
    pending: Mutex<PendingConfig>,
    changed: Condvar,
}

/// Serializes configuration writes, retaining only the latest pending snapshot.
pub struct ConfigWriter {
    queue: Arc<ConfigWriteQueue>,
    last_submitted: ConfigV2,
    worker: Option<JoinHandle<io::Result<()>>>,
}

impl ConfigWriter {
    pub fn new(path: PathBuf, initial: ConfigV2) -> io::Result<Self> {
        Self::spawn(initial, move |config| config.save_to_path(&path))
    }

    fn spawn(
        initial: ConfigV2,
        write: impl FnMut(&ConfigV2) -> io::Result<()> + Send + 'static,
    ) -> io::Result<Self> {
        let queue = Arc::new(ConfigWriteQueue::default());
        let worker_queue = Arc::clone(&queue);
        let last_saved = initial.clone();
        let worker = thread::Builder::new()
            .name("deskmate-config-writer".into())
            .spawn(move || run_writer(&worker_queue, last_saved, write))?;
        Ok(Self {
            queue,
            last_submitted: initial,
            worker: Some(worker),
        })
    }

    pub fn submit(&mut self, config: &ConfigV2) {
        if self.worker.is_none() || &self.last_submitted == config {
            return;
        }
        self.last_submitted = config.clone();
        self.queue.pending.lock().unwrap().latest = Some(config.clone());
        self.queue.changed.notify_one();
    }

    /// Finishes any in-progress write and attempts to save the newest snapshot before returning.
    pub fn flush(&mut self) -> io::Result<()> {
        let Some(worker) = self.worker.take() else {
            return Ok(());
        };
        self.queue.pending.lock().unwrap().closing = true;
        self.queue.changed.notify_one();
        worker
            .join()
            .map_err(|_| io::Error::other("configuration writer panicked"))?
    }
}

impl Drop for ConfigWriter {
    fn drop(&mut self) {
        if let Err(err) = self.flush() {
            eprintln!("保存桌面配置失败：{err}");
        }
    }
}

fn run_writer(
    queue: &ConfigWriteQueue,
    mut last_saved: ConfigV2,
    mut write: impl FnMut(&ConfigV2) -> io::Result<()>,
) -> io::Result<()> {
    let mut retry = None;
    loop {
        let idle = |pending: &mut PendingConfig| pending.latest.is_none() && !pending.closing;
        let pending = queue.pending.lock().unwrap();
        let mut pending = if retry.is_some() {
            queue
                .changed
                .wait_timeout_while(pending, RETRY_DELAY, idle)
                .unwrap()
                .0
        } else {
            queue.changed.wait_while(pending, idle).unwrap()
        };
        let closing = pending.closing;
        let is_retry = pending.latest.is_none() && retry.is_some();
        let next = pending.latest.take().or(retry.take());
        drop(pending);

        let Some(next) = next else {
            return Ok(());
        };
        let result = if next == last_saved {
            Ok(())
        } else {
            write(&next)
        };
        if closing {
            return result;
        }
        match result {
            Ok(()) => last_saved = next,
            Err(err) => {
                if !is_retry {
                    eprintln!("保存桌面配置失败，将重试：{err}");
                }
                retry = Some(next);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc;
    use tempfile::tempdir;

    fn config_with_port(port: u16) -> ConfigV2 {
        let mut config = ConfigV2::default();
        config.preferences.lan_tcp_port = port;
        config
    }

    #[test]
    fn flush_waits_for_in_flight_write_and_coalesces_to_latest() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("config-v2.json");
        let initial = ConfigV2::default();
        let (started, writes) = mpsc::channel();
        let (release, wait) = mpsc::channel();
        let save_path = path.clone();
        let mut writer = ConfigWriter::spawn(initial.clone(), move |config| {
            let port = config.preferences.lan_tcp_port;
            started.send(port).unwrap();
            if port == 19920 {
                wait.recv_timeout(Duration::from_secs(5)).unwrap();
            }
            config.save_to_path(&save_path)
        })
        .unwrap();

        writer.submit(&config_with_port(19920));
        assert_eq!(writes.recv_timeout(Duration::from_secs(5)).unwrap(), 19920);
        writer.submit(&config_with_port(19921));
        // Return to the initially saved config while a different write is in flight.
        writer.submit(&initial);
        release.send(()).unwrap();
        writer.flush().unwrap();
        assert_eq!(writes.into_iter().collect::<Vec<_>>(), [19820]);
        assert_eq!(ConfigV2::load_from_path(&path).unwrap(), initial);
    }

    #[test]
    fn failed_write_is_retried_without_another_config_change() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("config-v2.json");
        let latest = config_with_port(19920);
        let (completed, results) = mpsc::channel();
        let save_path = path.clone();
        let mut attempts = 0;
        let mut writer = ConfigWriter::spawn(ConfigV2::default(), move |config| {
            attempts += 1;
            let result = if attempts == 1 {
                Err(io::Error::from(io::ErrorKind::PermissionDenied))
            } else {
                config.save_to_path(&save_path)
            };
            completed.send(result.is_ok()).unwrap();
            result
        })
        .unwrap();

        writer.submit(&latest);
        assert!(!results.recv_timeout(Duration::from_secs(5)).unwrap());
        assert!(results.recv_timeout(Duration::from_secs(5)).unwrap());
        writer.flush().unwrap();
        assert_eq!(ConfigV2::load_from_path(&path).unwrap(), latest);
    }

    #[test]
    fn flush_reports_a_persistent_write_failure() {
        let mut writer = ConfigWriter::spawn(ConfigV2::default(), |_| {
            Err(io::Error::from(io::ErrorKind::PermissionDenied))
        })
        .unwrap();
        writer.submit(&config_with_port(19920));
        assert_eq!(
            writer.flush().unwrap_err().kind(),
            io::ErrorKind::PermissionDenied
        );
    }
}
