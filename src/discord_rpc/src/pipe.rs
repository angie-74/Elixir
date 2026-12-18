use std::io::{self, Error, ErrorKind};
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};
use windows_sys::Win32::{
    Foundation::{
        GetLastError, ERROR_IO_PENDING, ERROR_MORE_DATA, ERROR_OPERATION_ABORTED, ERROR_PIPE_BUSY,
        GENERIC_READ, GENERIC_WRITE, INVALID_HANDLE_VALUE, WAIT_OBJECT_0, WAIT_TIMEOUT,
    },
    Storage::FileSystem::{
        CreateFileW, ReadFile, WriteFile, FILE_FLAG_OVERLAPPED, OPEN_EXISTING,
        SECURITY_IDENTIFICATION, SECURITY_SQOS_PRESENT,
    },
    System::{
        Pipes::{PeekNamedPipe, WaitNamedPipeW},
        Threading::{CreateEventW, ResetEvent, WaitForSingleObject},
        IO::{CancelIoEx, GetOverlappedResult, OVERLAPPED},
    },
};

const LOCAL_PREFIX: &str = r"\\.\pipe\";
const POLL_MS: u32 = 10;
const WRITE_TIMEOUT: Duration = Duration::from_secs(2);

pub(crate) struct Pipe {
    file: OwnedHandle,
    event: OwnedHandle,
}

fn check_stop(stop: &AtomicBool) -> io::Result<()> {
    if stop.load(Ordering::Acquire) {
        Err(ErrorKind::Interrupted.into())
    } else {
        Ok(())
    }
}

fn path(prefix: &str, index: u8) -> io::Result<Vec<u16>> {
    let prefix = if prefix.is_empty() {
        r"\\.\pipe\discord-ipc-"
    } else {
        prefix
    };
    if prefix.contains('\0')
        || !prefix.get(..LOCAL_PREFIX.len()).is_some_and(|p| {
            p.eq_ignore_ascii_case(LOCAL_PREFIX) || p.eq_ignore_ascii_case(r"\\?\pipe\")
        })
    {
        return Err(Error::new(
            ErrorKind::InvalidInput,
            "Expected a local named pipe prefix",
        ));
    }
    Ok(format!("{prefix}{index}\0").encode_utf16().collect())
}

impl Pipe {
    pub fn connect(prefix: &str, index: u8, stop: &AtomicBool) -> io::Result<Self> {
        check_stop(stop)?;
        let name = path(prefix, index)?;
        let open = || unsafe {
            CreateFileW(
                name.as_ptr(),
                GENERIC_READ | GENERIC_WRITE,
                0,
                null(),
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                null_mut(),
            )
        };
        let mut handle = open();
        if handle == INVALID_HANDLE_VALUE && unsafe { GetLastError() } == ERROR_PIPE_BUSY {
            if unsafe { WaitNamedPipeW(name.as_ptr(), POLL_MS) } == 0 {
                return Err(Error::last_os_error());
            }
            check_stop(stop)?;
            handle = open();
        }
        if handle == INVALID_HANDLE_VALUE {
            return Err(Error::last_os_error());
        }
        let file = unsafe { OwnedHandle::from_raw_handle(handle) };
        check_stop(stop)?;
        let event = unsafe { CreateEventW(null(), 1, 0, null()) };
        if event.is_null() {
            return Err(Error::last_os_error());
        }
        Ok(Self {
            file,
            event: unsafe { OwnedHandle::from_raw_handle(event) },
        })
    }

    fn wait(&self, deadline: Option<Instant>, stop: &AtomicBool) -> io::Result<()> {
        loop {
            check_stop(stop)?;
            let wait = match deadline {
                Some(limit) => {
                    let left = limit.saturating_duration_since(Instant::now());
                    if left.is_zero() {
                        return Err(ErrorKind::TimedOut.into());
                    }
                    left.as_millis().clamp(1, POLL_MS as u128) as u32
                }
                None => 0,
            };
            match unsafe { WaitForSingleObject(self.event.as_raw_handle(), wait) } {
                WAIT_OBJECT_0 => return Ok(()),
                WAIT_TIMEOUT if deadline.is_some() => continue,
                WAIT_TIMEOUT => return Err(ErrorKind::WouldBlock.into()),
                _ => return Err(Error::last_os_error()),
            }
        }
    }

    fn transfer(
        &self,
        deadline: Option<Instant>,
        stop: &AtomicBool,
        start: impl FnOnce(*mut OVERLAPPED) -> i32,
    ) -> io::Result<usize> {
        let file = self.file.as_raw_handle();
        let event = self.event.as_raw_handle();
        if unsafe { ResetEvent(event) } == 0 {
            return Err(Error::last_os_error());
        }
        let mut state = OVERLAPPED {
            hEvent: event,
            ..Default::default()
        };
        let op = std::ptr::addr_of_mut!(state);
        let mut cancellation = None;
        if start(op) == 0 {
            match unsafe { GetLastError() } {
                ERROR_IO_PENDING => {
                    if let Err(error) = self.wait(deadline, stop) {
                        unsafe { CancelIoEx(file, op) };
                        cancellation = Some(error);
                    }
                }
                ERROR_MORE_DATA if deadline.is_none() => {}
                status => return Err(Error::from_raw_os_error(status as i32)),
            }
        }
        let mut count = 0;
        if unsafe { GetOverlappedResult(file, op, &mut count, 1) } == 0 {
            let status = unsafe { GetLastError() };
            if status == ERROR_OPERATION_ABORTED {
                if let Some(error) = cancellation {
                    return Err(error);
                }
            }
            if status != ERROR_MORE_DATA || count == 0 || deadline.is_some() {
                return Err(Error::from_raw_os_error(status as i32));
            }
        }
        Ok(count as usize)
    }

    pub fn read(&mut self, buffer: &mut [u8], stop: &AtomicBool) -> io::Result<usize> {
        check_stop(stop)?;
        if buffer.is_empty() {
            return Ok(0);
        }
        let file = self.file.as_raw_handle();
        let mut available = 0;
        if unsafe { PeekNamedPipe(file, null_mut(), 0, null_mut(), &mut available, null_mut()) }
            == 0
        {
            return Err(Error::last_os_error());
        }
        if available == 0 {
            return Err(ErrorKind::WouldBlock.into());
        }
        let size = buffer.len().min(available as usize) as u32;
        self.transfer(None, stop, |op| unsafe {
            ReadFile(file, buffer.as_mut_ptr(), size, null_mut(), op)
        })
    }

    pub fn write_all(&mut self, mut bytes: &[u8], stop: &AtomicBool) -> io::Result<()> {
        let deadline = Instant::now() + WRITE_TIMEOUT;
        while !bytes.is_empty() {
            check_stop(stop)?;
            if Instant::now() >= deadline {
                return Err(ErrorKind::TimedOut.into());
            }
            let size = bytes.len().min(u32::MAX as usize) as u32;
            let count = self.transfer(Some(deadline), stop, |op| unsafe {
                WriteFile(
                    self.file.as_raw_handle(),
                    bytes.as_ptr(),
                    size,
                    null_mut(),
                    op,
                )
            })?;
            if count == 0 {
                return Err(ErrorKind::WriteZero.into());
            }
            bytes = &bytes[count..];
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs::File;
    use std::io::{Read, Write};
    use std::sync::atomic::AtomicUsize;
    use windows_sys::Win32::{
        Storage::FileSystem::{FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_ACCESS_DUPLEX},
        System::Pipes::{
            CreateNamedPipeW, SetNamedPipeHandleState, PIPE_READMODE_MESSAGE,
            PIPE_REJECT_REMOTE_CLIENTS, PIPE_TYPE_MESSAGE,
        },
    };

    fn pair(mode: u32) -> (File, Pipe, String) {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let prefix = format!(
            r"\\.\pipe\elixir-rpc-test-{}-{}-",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        );
        let name = path(&prefix, 8).unwrap();
        let handle = unsafe {
            CreateNamedPipeW(
                name.as_ptr(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                mode | PIPE_REJECT_REMOTE_CLIENTS,
                1,
                4096,
                4096,
                100,
                null(),
            )
        };
        assert_ne!(handle, INVALID_HANDLE_VALUE, "{}", Error::last_os_error());
        let server = unsafe { File::from_raw_handle(handle) };
        let pipe = Pipe::connect(&prefix, 8, &AtomicBool::new(false)).unwrap();
        (server, pipe, prefix)
    }

    #[test]
    fn addresses_default_and_custom_pipes() {
        assert_eq!(
            String::from_utf16(&path("", 3).unwrap()).unwrap(),
            "\\\\.\\pipe\\discord-ipc-3\0"
        );
        assert_eq!(
            String::from_utf16(&path(r"\\.\pipe\локальный-", 12).unwrap()).unwrap(),
            "\\\\.\\pipe\\локальный-12\0"
        );
        assert!(path("bad\0name", 0).is_err());
        assert!(path(r"\\server\pipe\remote", 0).is_err());
    }

    #[test]
    fn fragmented_reads_and_closed_peer() {
        let stop = AtomicBool::new(false);
        for mode in [0, PIPE_TYPE_MESSAGE] {
            let (mut server, mut pipe, prefix) = pair(mode);
            assert!(Pipe::connect(&prefix, 8, &stop).is_err());
            if mode != 0 {
                assert_ne!(
                    unsafe {
                        SetNamedPipeHandleState(
                            pipe.file.as_raw_handle(),
                            &PIPE_READMODE_MESSAGE,
                            null(),
                            null(),
                        )
                    },
                    0
                );
            }
            let mut chunk = [0u8; 7];
            assert_eq!(
                pipe.read(&mut chunk, &stop).unwrap_err().kind(),
                ErrorKind::WouldBlock
            );
            let payload: Vec<u8> = (0..253).collect();
            for piece in payload.chunks(81) {
                server.write_all(piece).unwrap();
            }
            let mut received = Vec::new();
            while received.len() < payload.len() {
                let count = pipe.read(&mut chunk, &stop).unwrap();
                assert!(count > 0);
                received.extend_from_slice(&chunk[..count]);
            }
            assert_eq!(received, payload);
            pipe.write_all(&payload, &stop).unwrap();
            let mut echoed = vec![0u8; payload.len()];
            server.read_exact(&mut echoed).unwrap();
            assert_eq!(echoed, payload);
            drop(server);
            assert!(matches!(pipe.read(&mut chunk, &stop), Ok(0) | Err(_)));
            assert!(pipe.write_all(b"closed", &stop).is_err());
        }
    }

    #[test]
    fn transfers_more_than_the_pipe_buffer() {
        for mode in [0, PIPE_TYPE_MESSAGE] {
            let (mut server, mut pipe, _) = pair(mode);
            let payload: Vec<u8> = (0..=255).cycle().take(256 * 1024).collect();
            let mut received = Vec::with_capacity(payload.len());
            std::thread::scope(|scope| {
                let expected = &payload;
                let worker = scope.spawn(move || pipe.write_all(expected, &AtomicBool::new(false)));
                let mut part = [0u8; 511];
                while received.len() < payload.len() {
                    let n = server.read(&mut part).unwrap();
                    assert_ne!(n, 0);
                    received.extend_from_slice(&part[..n]);
                }
                worker.join().unwrap().unwrap();
            });
            assert_eq!(received, payload);
        }
    }

    #[test]
    fn cancellation_interrupts_a_stalled_write() {
        let (_server, mut pipe, prefix) = pair(0);
        let stop = AtomicBool::new(true);
        assert_eq!(
            Pipe::connect(&prefix, 7, &stop).err().unwrap().kind(),
            ErrorKind::Interrupted
        );
        assert_eq!(
            pipe.read(&mut [0u8; 1], &stop).unwrap_err().kind(),
            ErrorKind::Interrupted
        );
        stop.store(false, Ordering::Release);
        std::thread::scope(|scope| {
            scope.spawn(|| {
                std::thread::sleep(Duration::from_millis(40));
                stop.store(true, Ordering::Release);
            });
            let now = Instant::now();
            let error = pipe.write_all(&vec![7; 1024 * 1024], &stop).unwrap_err();
            assert_eq!(error.kind(), ErrorKind::Interrupted);
            assert!(now.elapsed() < WRITE_TIMEOUT);
        });
    }
}
