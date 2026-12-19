//! phronesis, compiled from vendored C, with its Janet pack embedded.
//!
//! [`ffi`] is the C API as `include/phronesis/supervisor.h` declares it,
//! plus the two ShellCheck shims from `csrc/shell_encode.c`. [`Supervisor`]
//! wraps the calls a shell guard makes: open a seat, bind it to a
//! workspace, judge one argv. [`install_pack`] writes the embedded pack to
//! the cache in the layout phronesis trusts and names it through the
//! environment, once per pack content.

use std::ffi::{CStr, CString};
use std::io;
use std::path::{Path, PathBuf};

/// The phronesis version this crate carries.
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

include!(concat!(env!("OUT_DIR"), "/pack.rs"));

/// The embedded pack: `(path under policy/, bytes)`, `shell.janet` and
/// `seat.janet` first, then `lib/*.janet` in name order.
#[must_use]
pub fn pack_files() -> &'static [(&'static str, &'static [u8])] {
    PACK
}

/// The C API.
pub mod ffi {
    use libc::{c_char, c_int, pid_t};

    /// An opaque seat.
    #[repr(C)]
    #[allow(non_camel_case_types)]
    pub struct phronesis_supervisor_t {
        _private: [u8; 0],
    }

    extern "C" {
        pub fn phronesis_version_string() -> *const c_char;
        pub fn phronesis_api_version() -> c_int;
        pub fn phronesis_supervisor_open(
            out: *mut *mut phronesis_supervisor_t,
            state_dir: *const c_char,
            runtime_dir: *const c_char,
        ) -> c_int;
        pub fn phronesis_supervisor_bind(
            s: *mut phronesis_supervisor_t,
            agent_id: *const c_char,
            mode: *const c_char,
            workspace: *const c_char,
            pid: pid_t,
        ) -> c_int;
        pub fn phronesis_supervisor_close(s: *mut phronesis_supervisor_t);
        /// Build a ShellCheck for `argv` in `cwd` and judge it; `out` is a
        /// malloc'd PolicyDecision message the caller frees.
        pub fn ljos_phronesis_check_shell(
            s: *mut phronesis_supervisor_t,
            agent_hi: u64,
            agent_lo: u64,
            cwd: *const c_char,
            argv: *const *const c_char,
            argc: c_int,
            out: *mut *mut u8,
            out_len: *mut usize,
        ) -> c_int;
        /// Read the decision, its reason code and the pack's text out of a
        /// PolicyDecision message.
        pub fn ljos_phronesis_read_decision(
            input: *const u8,
            in_len: usize,
            decision: *mut u16,
            code: *mut u16,
            reason: *mut c_char,
            reason_len: usize,
        ) -> c_int;
    }
}

/// The version string the linked library reports.
#[must_use]
pub fn linked_version() -> String {
    // SAFETY: the library returns a pointer to a static NUL-terminated string.
    unsafe { CStr::from_ptr(ffi::phronesis_version_string()) }
        .to_string_lossy()
        .into_owned()
}

/// A pack's outcome for one line.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Decision {
    Deny,
    Allow,
    Prompt,
}

/// What the pack said about one argv.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Verdict {
    pub decision: Decision,
    /// The PolicyReason code, as the schema numbers it.
    pub code: u16,
    /// The pack's own words, empty when it gave none.
    pub reason: String,
}

/// The entries the pack offers.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Entry {
    /// The default law, `shell.janet`.
    Shell,
    /// The default law plus the seat's package and Python rules,
    /// `seat.janet`.
    Seat,
}

impl Entry {
    #[must_use]
    pub fn file_name(self) -> &'static str {
        match self {
            Entry::Shell => "shell.janet",
            Entry::Seat => "seat.janet",
        }
    }
}

fn hash_pack() -> u64 {
    // FNV-1a over every file's name and bytes: the directory name changes
    // with the pack, so two crate versions never share one.
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    let mut eat = |bytes: &[u8]| {
        for b in bytes {
            h ^= u64::from(*b);
            h = h.wrapping_mul(0x0100_0000_01b3);
        }
    };
    for (name, bytes) in PACK {
        eat(name.as_bytes());
        eat(&[0]);
        eat(bytes);
        eat(&[0]);
    }
    h
}

fn cache_base() -> PathBuf {
    std::env::var_os("XDG_CACHE_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".cache")))
        .unwrap_or_else(std::env::temp_dir)
        .join("phronesis-sys")
}

fn unique_tmp_path(dest: &Path) -> io::Result<PathBuf> {
    use std::sync::atomic::{AtomicU64, Ordering};
    static SEQ: AtomicU64 = AtomicU64::new(0);
    let n = SEQ.fetch_add(1, Ordering::Relaxed);
    let name = dest
        .file_name()
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "path has no file name"))?
        .to_string_lossy();
    let tmp_name = format!(".{name}.tmp.{}.{n}", std::process::id());
    Ok(dest.with_file_name(tmp_name))
}

fn write_tmp_and_rename(tmp: &Path, dest: &Path, bytes: &[u8]) -> io::Result<()> {
    use std::io::Write;
    let mut file = std::fs::File::create(tmp)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    drop(file);
    std::fs::rename(tmp, dest)
}

fn write_atomic_synced(dest: &Path, bytes: &[u8]) -> io::Result<()> {
    let tmp = unique_tmp_path(dest)?;
    let result = write_tmp_and_rename(&tmp, dest, bytes);
    if result.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    result
}

fn sync_dir(dir: &Path) -> io::Result<()> {
    #[cfg(unix)]
    {
        let dir_file = std::fs::File::open(dir)?;
        match dir_file.sync_all() {
            Ok(()) => Ok(()),
            Err(e) if e.raw_os_error() == Some(libc::EINVAL) => Ok(()),
            Err(e) => Err(e),
        }
    }
    #[cfg(not(unix))]
    {
        let _ = dir;
        Ok(())
    }
}

/// Write the embedded pack under `base` as `<hash>/share/phronesis/policy`,
/// the layout phronesis trusts, and return the prefix `<base>/<hash>`. A
/// prefix already holding the pack is left as it is.
///
/// # Errors
///
/// The directory cannot be made or a file cannot be written.
pub fn install_pack_in(base: &Path) -> io::Result<PathBuf> {
    let prefix = base.join(format!("{:016x}", hash_pack()));
    let policy = prefix.join("share/phronesis/policy");
    let done = prefix.join(".complete");
    if done.is_file() {
        return Ok(prefix);
    }
    let lib_dir = policy.join("lib");
    std::fs::create_dir_all(&lib_dir)?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&prefix, std::fs::Permissions::from_mode(0o700))?;
    }
    for (name, bytes) in PACK {
        let path = policy.join(name);
        let extra_parent = path.parent().filter(|p| *p != policy && *p != lib_dir);
        if let Some(parent) = extra_parent {
            std::fs::create_dir_all(parent)?;
        }
        write_atomic_synced(&path, bytes)?;
        if let Some(parent) = extra_parent {
            sync_dir(parent)?;
        }
    }
    sync_dir(&lib_dir)?;
    sync_dir(&policy)?;
    sync_dir(&prefix.join("share/phronesis"))?;
    sync_dir(&prefix.join("share"))?;
    sync_dir(&prefix)?;
    write_atomic_synced(&done, b"")?;
    sync_dir(&prefix)?;
    Ok(prefix)
}

/// [`install_pack_in`] under `$XDG_CACHE_HOME/phronesis-sys`, else
/// `~/.cache/phronesis-sys`.
///
/// # Errors
///
/// As [`install_pack_in`].
pub fn install_pack() -> io::Result<PathBuf> {
    install_pack_in(&cache_base())
}

/// Point phronesis at the embedded pack's `entry`, unless the process
/// already names a pack with `PHRONESIS_JANET_PACK`. Sets
/// `PHRONESIS_PREFIX`, `PHRONESIS_PACK_ROOT` and `PHRONESIS_JANET_PACK`.
///
/// # Errors
///
/// As [`install_pack`].
pub fn name_embedded_pack(entry: Entry) -> io::Result<PathBuf> {
    if let Some(named) = std::env::var_os("PHRONESIS_JANET_PACK") {
        return Ok(PathBuf::from(named));
    }
    let prefix = install_pack()?;
    let share = prefix.join("share/phronesis");
    let pack = share.join("policy").join(entry.file_name());
    std::env::set_var("PHRONESIS_PREFIX", &prefix);
    std::env::set_var("PHRONESIS_PACK_ROOT", &share);
    std::env::set_var("PHRONESIS_JANET_PACK", &pack);
    Ok(pack)
}

/// One open seat.
///
/// A seat is not `Send`. The vendored Janet VM is thread-local, so the
/// seat stays on the thread that first judged with it.
pub struct Supervisor {
    raw: *mut ffi::phronesis_supervisor_t,
    /// Agent last bound, as the two halves of its 32 hex digits.
    /// Both zero until a bind succeeds.
    agent_hi: u64,
    agent_lo: u64,
}

/// `agent_hex` is 32 hex digits, the form `phronesis_agent_id_to_hex`
/// writes back. Zero is not an agent: the C helper encodes it as an
/// empty string and the workspace lookup misses.
fn parse_agent_id(agent_hex: &str) -> io::Result<(u64, u64)> {
    let bytes = agent_hex.as_bytes();
    if bytes.len() != 32 || !bytes.iter().all(|b| b.is_ascii_hexdigit()) {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "agent id is 32 hex digits",
        ));
    }
    let canonical = agent_hex.to_ascii_lowercase();
    let hi = u64::from_str_radix(&canonical[..16], 16)
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "agent id is 32 hex digits"))?;
    let lo = u64::from_str_radix(&canonical[16..], 16)
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "agent id is 32 hex digits"))?;
    if hi == 0 && lo == 0 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "agent id is zero",
        ));
    }
    Ok((hi, lo))
}

fn c_path(p: &Path) -> io::Result<CString> {
    #[cfg(unix)]
    let bytes = {
        use std::os::unix::ffi::OsStrExt;
        p.as_os_str().as_bytes()
    };
    #[cfg(not(unix))]
    let lossy = p.to_string_lossy();
    #[cfg(not(unix))]
    let bytes = lossy.as_bytes();
    CString::new(bytes).map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "path holds a NUL"))
}

impl Supervisor {
    /// Open a seat keeping its state under `state_dir` and its runtime
    /// records under `runtime_dir`.
    ///
    /// # Errors
    ///
    /// The library refused the directories.
    pub fn open(state_dir: &Path, runtime_dir: &Path) -> io::Result<Self> {
        let state = c_path(state_dir)?;
        let runtime = c_path(runtime_dir)?;
        let mut raw: *mut ffi::phronesis_supervisor_t = std::ptr::null_mut();
        // SAFETY: both strings are NUL-terminated and outlive the call.
        let rc =
            unsafe { ffi::phronesis_supervisor_open(&mut raw, state.as_ptr(), runtime.as_ptr()) };
        if rc != 0 || raw.is_null() {
            return Err(io::Error::other(format!("phronesis_supervisor_open: {rc}")));
        }
        Ok(Self {
            raw,
            agent_hi: 0,
            agent_lo: 0,
        })
    }

    /// Bind `agent_hex` (32 hex digits) in `mode` to `workspace`.
    ///
    /// The id is stored in lowercase. Shell checks name that agent, which
    /// is the one the workspace lookup re-encodes. A busy slot (`-4`) is
    /// tried again briefly; an already bound seat (`-2`) is not an error.
    ///
    /// # Errors
    ///
    /// The id is not 32 hex digits, it is zero, or the library refused it.
    pub fn bind(&mut self, agent_hex: &str, mode: &str, workspace: &Path) -> io::Result<()> {
        let (hi, lo) = parse_agent_id(agent_hex)?;
        let canonical = format!("{hi:016x}{lo:016x}");
        let agent = CString::new(canonical)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "agent id holds a NUL"))?;
        let mode_c = CString::new(mode)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "mode holds a NUL"))?;
        let ws = c_path(workspace)?;
        let stagger = (u64::from(std::process::id()) % 32) * 50;
        let mut tries = 0u64;
        loop {
            // SAFETY: the seat is open and every string is NUL-terminated.
            let rc = unsafe {
                ffi::phronesis_supervisor_bind(
                    self.raw,
                    agent.as_ptr(),
                    mode_c.as_ptr(),
                    ws.as_ptr(),
                    0,
                )
            };
            match rc {
                0 | -2 => {
                    self.agent_hi = hi;
                    self.agent_lo = lo;
                    return Ok(());
                }
                -4 if tries < 20 => {
                    let pause = 200 + stagger + tries * 100;
                    std::thread::sleep(std::time::Duration::from_micros(pause));
                    tries += 1;
                }
                other => {
                    return Err(io::Error::other(format!(
                        "phronesis_supervisor_bind: {other}"
                    )))
                }
            }
        }
    }

    /// Judge `argv` as run in `cwd`.
    ///
    /// # Errors
    ///
    /// The library gave no decision.
    pub fn check_shell(&mut self, cwd: &Path, argv: &[String]) -> io::Result<Verdict> {
        if self.agent_hi == 0 && self.agent_lo == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "seat is not bound",
            ));
        }
        let argc = libc::c_int::try_from(argv.len())
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "too many words"))?;
        let cwd_c = c_path(cwd)?;
        // An interior NUL is not an empty word. Collapsing it would judge
        // a different command than the one the caller holds.
        let mut words: Vec<CString> = Vec::with_capacity(argv.len());
        for a in argv {
            words.push(CString::new(a.as_str()).map_err(|_| {
                io::Error::new(io::ErrorKind::InvalidInput, "argv word holds a NUL")
            })?);
        }
        let ptrs: Vec<*const libc::c_char> = words.iter().map(|word| word.as_ptr()).collect();
        let mut out: *mut u8 = std::ptr::null_mut();
        let mut out_len: usize = 0;
        // SAFETY: the seat is open; `ptrs` holds `argc` valid C strings; `out`
        // and `out_len` are valid for writes. `agent_hi`/`agent_lo` are the
        // pair bind stored.
        let rc = unsafe {
            ffi::ljos_phronesis_check_shell(
                self.raw,
                self.agent_hi,
                self.agent_lo,
                cwd_c.as_ptr(),
                ptrs.as_ptr(),
                argc,
                &mut out,
                &mut out_len,
            )
        };
        if rc != 0 || out.is_null() || out_len == 0 {
            if !out.is_null() {
                // SAFETY: the shim malloc'd `out`.
                unsafe { libc::free(out.cast()) };
            }
            return Err(io::Error::other("phronesis gave no decision"));
        }
        let mut decision: u16 = 0;
        let mut code: u16 = 0;
        let mut reason = [0 as libc::c_char; 512];
        // SAFETY: `out` holds `out_len` bytes; `reason` is a buffer of its
        // stated length.
        let rrc = unsafe {
            ffi::ljos_phronesis_read_decision(
                out,
                out_len,
                &mut decision,
                &mut code,
                reason.as_mut_ptr(),
                reason.len(),
            )
        };
        // SAFETY: the shim malloc'd `out`, read once above.
        unsafe { libc::free(out.cast()) };
        if rrc != 0 {
            return Err(io::Error::other("phronesis decision did not parse"));
        }
        // SAFETY: the shim NUL-terminates `reason` within its length.
        let c_reason = unsafe { CStr::from_ptr(reason.as_ptr()) };
        let text = if c_reason.is_empty() {
            String::new()
        } else {
            c_reason.to_string_lossy().into_owned()
        };
        Ok(Verdict {
            decision: match decision {
                1 => Decision::Allow,
                2 => Decision::Prompt,
                _ => Decision::Deny,
            },
            code,
            reason: text,
        })
    }
}

impl Drop for Supervisor {
    fn drop(&mut self) {
        // SAFETY: `raw` came from a successful open and is closed once.
        unsafe { ffi::phronesis_supervisor_close(self.raw) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::OsString;
    use std::sync::Mutex;

    static ENV_LOCK: Mutex<()> = Mutex::new(());

    struct EnvRestore {
        saved: Vec<(&'static str, Option<OsString>)>,
    }

    impl EnvRestore {
        fn capture(keys: &[&'static str]) -> Self {
            Self {
                saved: keys.iter().map(|&k| (k, std::env::var_os(k))).collect(),
            }
        }
    }

    impl Drop for EnvRestore {
        fn drop(&mut self) {
            for (k, v) in &self.saved {
                match v {
                    Some(val) => std::env::set_var(k, val),
                    None => std::env::remove_var(k),
                }
            }
        }
    }

    fn seat(dir: &Path, entry: Entry) -> Supervisor {
        seat_for(dir, entry, "00000000000000000000000000000001")
    }

    fn open_seat(dir: &Path, entry: Entry) -> Supervisor {
        // The pack is named once per process; the tests share the entry.
        let prefix = install_pack_in(&dir.join("cache")).unwrap();
        let share = prefix.join("share/phronesis");
        std::env::set_var("PHRONESIS_PREFIX", &prefix);
        std::env::set_var("PHRONESIS_PACK_ROOT", &share);
        std::env::set_var(
            "PHRONESIS_JANET_PACK",
            share.join("policy").join(entry.file_name()),
        );
        let state = dir.join("state");
        let runtime = dir.join("runtime");
        std::fs::create_dir_all(&state).unwrap();
        std::fs::create_dir_all(&runtime).unwrap();
        Supervisor::open(&state, &runtime).unwrap()
    }

    fn seat_for(dir: &Path, entry: Entry, agent: &str) -> Supervisor {
        let mut sup = open_seat(dir, entry);
        sup.bind(agent, "seat", dir).unwrap();
        sup
    }

    fn words(line: &str) -> Vec<String> {
        line.split_whitespace().map(str::to_string).collect()
    }

    #[test]
    fn the_linked_library_is_this_version() {
        assert_eq!(linked_version(), VERSION);
    }

    #[test]
    fn the_pack_is_written_once_in_the_trusted_layout() {
        let dir = tempfile::tempdir().unwrap();
        let prefix = install_pack_in(dir.path()).unwrap();
        assert!(prefix.join("share/phronesis/policy/shell.janet").is_file());
        assert!(prefix
            .join("share/phronesis/policy/lib/shell-danger.janet")
            .is_file());
        let again = install_pack_in(dir.path()).unwrap();
        assert_eq!(prefix, again);
        assert_eq!(
            std::fs::read(prefix.join("share/phronesis/policy/seat.janet")).unwrap(),
            pack_files()
                .iter()
                .find(|(n, _)| *n == "seat.janet")
                .unwrap()
                .1
        );
    }

    #[test]
    fn the_embedded_pack_judges_a_line() {
        let _env_guard = ENV_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let _restore = EnvRestore::capture(&[
            "PHRONESIS_PREFIX",
            "PHRONESIS_PACK_ROOT",
            "PHRONESIS_JANET_PACK",
        ]);
        let dir = tempfile::tempdir().unwrap();
        let mut sup = seat(dir.path(), Entry::Shell);
        let allowed = sup.check_shell(dir.path(), &words("ls -la")).unwrap();
        assert_eq!(allowed.decision, Decision::Allow, "{allowed:?}");
        let denied = sup.check_shell(dir.path(), &words("sudo id")).unwrap();
        assert_eq!(denied.decision, Decision::Deny, "{denied:?}");
        assert!(!denied.reason.is_empty(), "{denied:?}");
        let unstage = sup
            .check_shell(dir.path(), &words("git restore -S ."))
            .unwrap();
        assert_eq!(unstage.decision, Decision::Allow, "{unstage:?}");
        let discard = sup
            .check_shell(dir.path(), &words("git restore ."))
            .unwrap();
        assert_eq!(discard.decision, Decision::Deny, "{discard:?}");
        // A read of a credential store is refused with its rule id first,
        // and a count that prints no content is named apart from a read.
        // Same test: the Janet runtime lives on the thread that loaded it.
        let read = sup
            .check_shell(dir.path(), &words("cat /home/u/.ssh/id_rsa"))
            .unwrap();
        assert_eq!(read.decision, Decision::Deny, "{read:?}");
        assert!(read.reason.starts_with("reads-credential: "), "{read:?}");
        let count = sup
            .check_shell(dir.path(), &words("wc -c /home/u/.ssh/id_rsa"))
            .unwrap();
        assert_eq!(count.decision, Decision::Deny, "{count:?}");
        assert!(count.reason.starts_with("credential-count: "), "{count:?}");
        let plain = sup
            .check_shell(dir.path(), &words("cat README.md"))
            .unwrap();
        assert_eq!(plain.decision, Decision::Allow, "{plain:?}");
        // Janet's VM is thread-local. These stay in this test so they run
        // on the thread that initialized it.
        a_shell_check_names_the_agent_last_bound();
        an_uppercase_agent_id_is_the_same_slot_as_its_lowercase_form();
        an_overlong_word_is_field_too_long();
    }

    fn a_shell_check_names_the_agent_last_bound() {
        let dir = tempfile::tempdir().unwrap();
        let wide = dir.path().join("wide");
        let narrow = wide.join("narrow");
        std::fs::create_dir_all(&narrow).unwrap();
        let mut sup = open_seat(dir.path(), Entry::Shell);
        // Agent 1 owns the wide root. Agent 2, bound last, owns only the
        // nested root. The wide cwd is inside agent 1 and outside agent 2.
        sup.bind("00000000000000000000000000000001", "seat", &wide)
            .unwrap();
        sup.bind("00000000000000000000000000000002", "seat", &narrow)
            .unwrap();
        let outside = sup.check_shell(&wide, &words("ls -la")).unwrap();
        assert_eq!(outside.decision, Decision::Deny, "{outside:?}");
        let inside = sup.check_shell(&narrow, &words("ls -la")).unwrap();
        assert_eq!(inside.decision, Decision::Allow, "{inside:?}");
    }

    fn an_uppercase_agent_id_is_the_same_slot_as_its_lowercase_form() {
        let dir = tempfile::tempdir().unwrap();
        let mut sup = seat_for(dir.path(), Entry::Shell, "0000000000000000000000000000000A");
        let allowed = sup.check_shell(dir.path(), &words("ls -la")).unwrap();
        assert_eq!(allowed.decision, Decision::Allow, "{allowed:?}");
    }

    #[test]
    fn a_shell_check_refuses_an_unbound_seat_and_a_nul_word() {
        let _env_guard = ENV_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let dir = tempfile::tempdir().unwrap();
        let state = dir.path().join("state");
        let runtime = dir.path().join("runtime");
        std::fs::create_dir_all(&state).unwrap();
        std::fs::create_dir_all(&runtime).unwrap();
        let mut bare = Supervisor::open(&state, &runtime).unwrap();
        let unbound = bare.check_shell(dir.path(), &words("ls")).unwrap_err();
        assert_eq!(unbound.kind(), io::ErrorKind::InvalidInput);
        let bad_id = bare.bind("seat-agent", "seat", dir.path()).unwrap_err();
        assert_eq!(bad_id.kind(), io::ErrorKind::InvalidInput);
        let zero = bare
            .bind("00000000000000000000000000000000", "seat", dir.path())
            .unwrap_err();
        assert_eq!(zero.kind(), io::ErrorKind::InvalidInput);

        bare.bind("00000000000000000000000000000001", "seat", dir.path())
            .unwrap();
        let nul = bare
            .check_shell(dir.path(), &["ls".into(), "a\0b".into()])
            .unwrap_err();
        assert_eq!(nul.kind(), io::ErrorKind::InvalidInput);
    }

    fn an_overlong_word_is_field_too_long() {
        let dir = tempfile::tempdir().unwrap();
        let mut sup = seat(dir.path(), Entry::Shell);
        let word = "a".repeat(128 * 1024 + 1);
        let verdict = sup.check_shell(dir.path(), &["echo".into(), word]).unwrap();
        assert_eq!(verdict.decision, Decision::Deny, "{verdict:?}");
        assert_eq!(verdict.code, 5, "{verdict:?}");
    }
}
