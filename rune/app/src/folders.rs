//! The user's own folders, as each platform names them: where the settings, the recovery copies and the takes of
//! a project never saved are kept, and what `~` stands for. `None` when the environment names none.
//!
//! | | Linux and macOS | Windows |
//! |---|---|---|
//! | settings | `$XDG_CONFIG_HOME`, else `~/.config` | `%APPDATA%` |
//! | state | `$XDG_STATE_HOME`, else `~/.local/state` | `%LOCALAPPDATA%` |
//! | home | `$HOME` | `%USERPROFILE%` |

use std::ffi::OsString;
use std::path::PathBuf;

type Env<'a> = &'a dyn Fn(&str) -> Option<OsString>;

/// A folder the environment names; an empty value names none.
fn named(env: Env, var: &str) -> Option<PathBuf> {
    env(var).filter(|v| !v.is_empty()).map(PathBuf::from)
}

fn home_in(env: Env, windows: bool) -> Option<PathBuf> {
    named(env, if windows { "USERPROFILE" } else { "HOME" })
}

fn config_in(env: Env, windows: bool) -> Option<PathBuf> {
    if windows { named(env, "APPDATA") } else { named(env, "XDG_CONFIG_HOME").or_else(|| Some(home_in(env, false)?.join(".config"))) }
}

fn state_in(env: Env, windows: bool) -> Option<PathBuf> {
    if windows { named(env, "LOCALAPPDATA") } else { named(env, "XDG_STATE_HOME").or_else(|| Some(home_in(env, false)?.join(".local/state"))) }
}

fn process(var: &str) -> Option<OsString> {
    std::env::var_os(var)
}

pub fn home() -> Option<PathBuf> {
    home_in(&process, cfg!(windows))
}

/// `zene-rune` in the user's settings folder.
pub fn config() -> Option<PathBuf> {
    config_in(&process, cfg!(windows)).map(|d| d.join("zene-rune"))
}

/// `zene-rune` in the user's state folder, for what must outlive a reboot.
pub fn state() -> Option<PathBuf> {
    state_in(&process, cfg!(windows)).map(|d| d.join("zene-rune"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn each_platform_has_its_own_folders_and_an_empty_name_is_none() {
        let unix = |v: &str| match v {
            "HOME" => Some("/home/a".into()),
            "XDG_STATE_HOME" => Some("".into()),
            _ => None,
        };
        assert_eq!(config_in(&unix, false), Some("/home/a/.config".into()));
        assert_eq!(state_in(&unix, false), Some("/home/a/.local/state".into()));
        let named = |v: &str| (v == "XDG_CONFIG_HOME").then(|| "/cfg".into());
        assert_eq!((config_in(&named, false), state_in(&named, false)), (Some("/cfg".into()), None));
        // Windows sets no HOME of its own; a shell that does (Git's) changes nothing.
        let win = |v: &str| match v {
            "USERPROFILE" => Some(r"C:\Users\a".into()),
            "APPDATA" => Some(r"C:\Users\a\AppData\Roaming".into()),
            "LOCALAPPDATA" => Some(r"C:\Users\a\AppData\Local".into()),
            "HOME" => Some("/c/Users/a".into()),
            _ => None,
        };
        assert_eq!(home_in(&win, true), Some(r"C:\Users\a".into()));
        assert_eq!(config_in(&win, true), Some(r"C:\Users\a\AppData\Roaming".into()));
        assert_eq!(state_in(&win, true), Some(r"C:\Users\a\AppData\Local".into()));
    }

    #[test]
    fn this_machine_names_all_three() {
        assert!(home().is_some() && config().is_some() && state().is_some());
    }
}
