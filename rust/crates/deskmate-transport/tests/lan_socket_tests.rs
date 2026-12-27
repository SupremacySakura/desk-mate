use std::io::ErrorKind;
use std::net::SocketAddr;
use std::thread;
use std::time::{Duration, Instant};

use deskmate_protocol::{ByteIo, IoResult, IoStatus};
use deskmate_transport::lan_socket::{TcpByteIo, TcpListener, UdpSocket};

fn wait_for<T>(mut poll: impl FnMut() -> Option<T>) -> T {
    let deadline = Instant::now() + Duration::from_secs(2);
    loop {
        if let Some(value) = poll() {
            return value;
        }
        assert!(Instant::now() < deadline, "socket operation timed out");
        thread::sleep(Duration::from_millis(1));
    }
}

fn loopback() -> SocketAddr {
    ([127, 0, 0, 1], 0).into()
}

#[test]
fn tcp_stream_enforces_policy_and_reports_nonblocking_io_and_eof() {
    let listener = TcpListener::bind(loopback(), true).unwrap();
    let address = listener.local_addr().unwrap();
    assert!(listener.accept().unwrap().is_none());
    let timeout = Duration::from_secs(1);
    assert_eq!(
        TcpByteIo::connect(address, false, timeout)
            .unwrap_err()
            .kind(),
        ErrorKind::PermissionDenied
    );
    assert_eq!(
        TcpByteIo::connect(([8, 8, 8, 8], 53).into(), false, timeout)
            .unwrap_err()
            .kind(),
        ErrorKind::PermissionDenied
    );
    let mut outgoing = TcpByteIo::connect(address, true, timeout).unwrap();
    let mut incoming = wait_for(|| listener.accept().unwrap());
    assert_eq!(outgoing.peer(), address);
    let mut data = [0; 4];
    assert_eq!(incoming.read(&mut data), IoResult::would_block());
    assert_eq!(outgoing.write(b"desk"), IoResult::ok(4));
    let mut offset = 0;
    while offset < data.len() {
        offset += wait_for(|| {
            let result = incoming.read(&mut data[offset..]);
            match result.status {
                IoStatus::Ok => Some(result.bytes),
                IoStatus::WouldBlock => None,
                status => panic!("unexpected TCP status {status:?}"),
            }
        });
    }
    assert_eq!(&data, b"desk");
    assert_eq!(incoming.bytes_read(), 4);
    assert_eq!(outgoing.bytes_written(), 4);
    outgoing.cancel();
    assert_eq!(outgoing.write(b"no"), IoResult::closed());
    wait_for(|| (incoming.read(&mut data) == IoResult::closed()).then_some(()));
}

#[test]
fn udp_checks_both_endpoints_and_preserves_datagram_boundaries() {
    let outgoing = UdpSocket::bind(loopback(), false, true).unwrap();
    let incoming = UdpSocket::bind(loopback(), false, true).unwrap();
    let filtered = UdpSocket::bind(loopback(), false, false).unwrap();
    let mut data = [0; 16];
    let address = incoming.local_addr().unwrap();
    assert!(incoming.recv_from(&mut data).unwrap().is_none());
    assert_eq!(outgoing.send_to(b"a", address).unwrap(), 1);
    assert_eq!(outgoing.send_to(b"bc", address).unwrap(), 2);
    for expected in [b"a".as_slice(), b"bc".as_slice()] {
        let (count, peer) = wait_for(|| incoming.recv_from(&mut data).unwrap());
        assert_eq!(peer, outgoing.local_addr().unwrap());
        assert_eq!(&data[..count], expected);
    }
    let rejected = filtered.local_addr().unwrap();
    assert_eq!(outgoing.send_to(b"discard", rejected).unwrap(), 7);
    assert!(filtered.recv_from(&mut data).unwrap().is_none());
    assert_eq!(
        filtered.send_to(b"no", address).unwrap_err().kind(),
        ErrorKind::PermissionDenied
    );
}
