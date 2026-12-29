use deskmate_app::{DisplayNode, PerfSample};
use std::fmt;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PlatformError {
    NotSupported(String),
    InvalidArg(String),
    Internal(String),
}

impl fmt::Display for PlatformError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            PlatformError::NotSupported(s) => write!(f, "不支持: {s}"),
            PlatformError::InvalidArg(s) => write!(f, "参数错误: {s}"),
            PlatformError::Internal(s) => write!(f, "平台错误: {s}"),
        }
    }
}

impl std::error::Error for PlatformError {}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DockPolicy {
    Regular,
    Accessory,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DisplayPlacement {
    pub display_id: u32,
    pub origin_x: i32,
    pub origin_y: i32,
    pub is_primary: bool,
}

#[derive(Debug, Clone, PartialEq)]
pub struct NativeDisplay {
    pub id: u32,
    pub name: String,
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
    pub scale: f64,
    pub is_primary: bool,
    pub is_virtual: bool,
    pub is_deskmate_virtual: bool,
}

impl NativeDisplay {
    pub fn into_display_node(self) -> DisplayNode {
        let anchor_key = if self.is_primary {
            "primary".to_string()
        } else if self.is_deskmate_virtual {
            format!("dm:{}", self.id)
        } else {
            format!("ext:{}", self.id)
        };
        DisplayNode {
            id: self.id,
            name: self.name,
            x: self.x,
            y: self.y,
            width: self.width,
            height: self.height,
            scale: self.scale,
            is_primary: self.is_primary,
            is_virtual: self.is_virtual,
            is_deskmate_virtual: self.is_deskmate_virtual,
            anchor_key,
        }
    }
}

#[derive(Debug, Clone)]
pub enum HostBackendEvent {
    DisplaysChanged(Vec<NativeDisplay>),
    PerfSample(Box<PerfSample>),
    SystemAppearanceChanged { is_dark: bool },
    StateDirty { revision: u32 },
    ClipboardToast { message: String, is_warning: bool },
    OpenUpdate,
    LogLine(String),
}

pub trait DisplayCaptureBackend: Send {
    fn abi_version(&self) -> u32;
    fn enumerate_displays(&self) -> Result<Vec<NativeDisplay>, PlatformError>;
    fn request_refresh(&self) -> Result<(), PlatformError>;
}

pub trait SystemChromeBackend: Send {
    fn set_dock_policy(&self, policy: DockPolicy) -> Result<(), PlatformError>;
    fn show_notification(&self, title: &str, body: &str) -> Result<(), PlatformError>;
}

pub trait PlatformBackend: DisplayCaptureBackend + SystemChromeBackend {
    fn backend_name(&self) -> &'static str;
    /// Stops host resources before the application exits, even if handles remain shared.
    fn shutdown(&self) -> Result<(), PlatformError> {
        Ok(())
    }
    fn event_receiver(&self) -> &crossbeam_channel::Receiver<HostBackendEvent>;
    fn fetch_state_json(&self) -> Result<(u64, String), PlatformError>;
    fn exec_command(&self, command_id: &str, args_json: &str) -> Result<(), PlatformError>;
    fn apply_display_layout(&self, placements: &[DisplayPlacement]) -> Result<(), PlatformError>;
}
