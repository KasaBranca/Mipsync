use super::github::Asset;
use super::settings::{ensure_dir, HubSettings};
use std::collections::BTreeMap;
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

#[derive(Clone, Debug, serde::Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InstalledEditor {
    pub version: String,
    pub root_dir: String,
    pub engine_exe: Option<String>,
}

pub fn canonical_editor_version(version: &str) -> Option<String> {
    crate::version::canonical_version(version)
}

pub fn versions_equal(a: &str, b: &str) -> bool {
    match (canonical_editor_version(a), canonical_editor_version(b)) {
        (Some(a), Some(b)) => a == b,
        _ => false,
    }
}

pub fn list_installed(settings: &HubSettings) -> Result<Vec<InstalledEditor>, String> {
    let root = settings.installs_root_dir();
    if !root.is_dir() {
        return Ok(Vec::new());
    }
    let mut by_version = BTreeMap::<String, InstalledEditor>::new();
    for entry in fs::read_dir(&root).map_err(|e| e.to_string())? {
        let entry = entry.map_err(|e| e.to_string())?;
        if !entry.file_type().map_err(|e| e.to_string())?.is_dir() {
            continue;
        }
        let folder_name = entry.file_name().to_string_lossy().into_owned();
        // Legacy scaffolding builds are intentionally hidden from the Hub UI;
        // non-version folders (including `toolchains`) are not editor installs.
        let Some(version) = canonical_editor_version(&folder_name) else {
            continue;
        };
        if version.starts_with("v0.") {
            continue;
        }
        let root_dir = entry.path();
        let exe = find_engine_exe_in(&root_dir);
        let candidate = InstalledEditor {
            version,
            root_dir: root_dir.to_string_lossy().into_owned(),
            engine_exe: exe.map(|p| p.to_string_lossy().into_owned()),
        };

        // A legacy no-prefix folder and a current `v`-prefixed folder may both
        // exist. Expose one logical install and prefer the current folder.
        let replace = by_version
            .get(&candidate.version)
            .map(|current| {
                let current_name = Path::new(&current.root_dir)
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or_default();
                (current.engine_exe.is_none() && candidate.engine_exe.is_some())
                    || (current.engine_exe.is_some() == candidate.engine_exe.is_some()
                        && !current_name.starts_with('v') && folder_name.starts_with('v'))
            })
            .unwrap_or(true);
        if replace {
            by_version.insert(candidate.version.clone(), candidate);
        }
    }
    let mut result: Vec<_> = by_version.into_values().collect();
    result.sort_by(|a, b| {
        if crate::version::is_less(&a.version, &b.version) {
            std::cmp::Ordering::Greater
        } else if crate::version::is_less(&b.version, &a.version) {
            std::cmp::Ordering::Less
        } else {
            std::cmp::Ordering::Equal
        }
    });
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::{canonical_editor_version, versions_equal};

    #[test]
    fn canonicalizes_editor_versions() {
        assert_eq!(
            canonical_editor_version("2026.7.9").as_deref(),
            Some("v2026.7.9")
        );
        assert_eq!(
            canonical_editor_version("v2026.7.9").as_deref(),
            Some("v2026.7.9")
        );
        assert_eq!(
            canonical_editor_version("V2026.7.9").as_deref(),
            Some("v2026.7.9")
        );
    }

    #[test]
    fn rejects_non_editor_install_directories() {
        assert_eq!(canonical_editor_version("toolchains"), None);
        assert_eq!(canonical_editor_version("vtoolchains"), None);
        assert_eq!(canonical_editor_version("2026.7"), None);
    }

    #[test]
    fn compares_prefixed_and_unprefixed_versions() {
        assert!(versions_equal("v2026.7.9", "2026.7.9"));
        assert!(!versions_equal("v2026.7.9", "v2026.7.8"));
    }
}

pub fn install_release_asset(
    settings: &HubSettings,
    version: &str,
    asset: &Asset,
) -> Result<InstalledEditor, String> {
    let installs_root = settings.installs_root_dir();
    ensure_dir(&installs_root)?;

    let dest_dir = installs_root.join(version);
    if dest_dir.exists() {
        // Overwrite by removing existing directory.
        fs::remove_dir_all(&dest_dir).map_err(|e| e.to_string())?;
    }
    ensure_dir(&dest_dir)?;

    let tmp_zip = dest_dir.join("_download.zip");
    download_to_file(&asset.browser_download_url, &tmp_zip)?;

    extract_zip(&tmp_zip, &dest_dir)?;
    let _ = fs::remove_file(&tmp_zip);

    let exe = find_engine_exe_in(&dest_dir);
    Ok(InstalledEditor {
        version: version.to_string(),
        root_dir: dest_dir.to_string_lossy().into_owned(),
        engine_exe: exe.map(|p| p.to_string_lossy().into_owned()),
    })
}

pub fn install_from_url(
    settings: &HubSettings,
    version: &str,
    url: &str,
) -> Result<InstalledEditor, String> {
    let version = canonical_editor_version(version).ok_or("invalid editor version")?;
    if let Some(working) = list_installed(settings)?
        .into_iter()
        .find(|entry| entry.version == version && entry.engine_exe.is_some())
    {
        return Ok(working);
    }
    let installs_root = settings.installs_root_dir();
    ensure_dir(&installs_root)?;

    let dest_dir = installs_root.join(&version);
    let stamp = SystemTime::now().duration_since(UNIX_EPOCH).map_err(|e| e.to_string())?;
    let staging = installs_root.join(format!(".editor-install-{}-{}", std::process::id(), stamp.as_nanos()));
    fs::create_dir(&staging).map_err(|e| e.to_string())?;
    let unpacked = staging.join("editor");
    let backup = staging.join("previous");

    let result = (|| {
        let zip = staging.join("editor.zip");
        download_to_file(url, &zip)?;
        ensure_dir(&unpacked)?;
        extract_zip(&zip, &unpacked)?;
        let exe = find_engine_exe_in(&unpacked).ok_or("Editor executable is missing from the archive")?;
        let exe_path = dest_dir.join(exe.strip_prefix(&unpacked).map_err(|e| e.to_string())?);

        if dest_dir.exists() {
            if let Some(exe) = find_engine_exe_in(&dest_dir) {
                return Ok(exe);
            }
            fs::rename(&dest_dir, &backup).map_err(|e| e.to_string())?;
        }
        if let Err(e) = fs::rename(&unpacked, &dest_dir) {
            if backup.exists() {
                fs::rename(&backup, &dest_dir).map_err(|restore| {
                    format!("Could not install editor: {e}. Could not restore {}: {restore}", backup.display())
                })?;
            }
            return Err(e.to_string());
        }
        Ok(exe_path)
    })();

    if result.is_ok() || !backup.exists() {
        let _ = fs::remove_dir_all(&staging);
    }
    let exe = result?;
    Ok(InstalledEditor {
        version,
        root_dir: dest_dir.to_string_lossy().into_owned(),
        engine_exe: Some(exe.to_string_lossy().into_owned()),
    })
}

fn version_directories(settings: &HubSettings, version: &str) -> Result<Vec<PathBuf>, String> {
    let root = settings.installs_root_dir();
    if !root.is_dir() {
        return Ok(Vec::new());
    }
    let mut dirs = Vec::new();
    for entry in fs::read_dir(root).map_err(|e| e.to_string())? {
        let entry = entry.map_err(|e| e.to_string())?;
        if !versions_equal(&entry.file_name().to_string_lossy(), version)
            || !entry.file_type().map_err(|e| e.to_string())?.is_dir()
        {
            continue;
        }
        #[cfg(windows)]
        {
            use std::os::windows::fs::MetadataExt;
            const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;
            if entry.metadata().map_err(|e| e.to_string())?.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0 {
                continue;
            }
        }
        dirs.push(entry.path());
    }
    Ok(dirs)
}

pub fn installed_version_bytes(settings: &HubSettings, version: &str) -> Result<u64, String> {
    let mut bytes = 0u64;
    for dir in version_directories(settings, version)? {
        for entry in walkdir::WalkDir::new(dir) {
            let entry = entry.map_err(|e| e.to_string())?;
            if entry.file_type().is_file() {
                bytes = bytes.saturating_add(entry.metadata().map_err(|e| e.to_string())?.len());
            }
        }
    }
    Ok(bytes)
}

pub fn uninstall_version(settings: &HubSettings, version: &str) -> Result<(), String> {
    let dirs = version_directories(settings, version)?;
    if dirs.is_empty() {
        return Err(format!("No managed install directory found for {version}"));
    }

    #[cfg(windows)]
    for dir in &dirs {
        use std::os::windows::fs::OpenOptionsExt;
        if let Some(exe) = find_engine_exe_in(dir) {
            fs::OpenOptions::new()
                .write(true)
                .share_mode(0)
                .open(exe)
                .map_err(|e| format!("Close {version} before uninstalling, or check its file permissions: {e}"))?;
        }
    }

    for dir in dirs {
        fs::remove_dir_all(dir).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn download_to_file(url: &str, out_path: &Path) -> Result<(), String> {
    let client = reqwest::blocking::Client::builder()
        .user_agent("mipsync-hub")
        .build()
        .map_err(|e| e.to_string())?;
    let mut resp = client.get(url).send().map_err(|e| e.to_string())?;
    if !resp.status().is_success() {
        return Err(format!("download failed: {}", resp.status()));
    }
    let mut out = fs::File::create(out_path).map_err(|e| e.to_string())?;
    let mut buf = Vec::new();
    resp.read_to_end(&mut buf).map_err(|e| e.to_string())?;
    out.write_all(&buf).map_err(|e| e.to_string())
}

fn extract_zip(zip_path: &Path, dest_dir: &Path) -> Result<(), String> {
    let file = fs::File::open(zip_path).map_err(|e| e.to_string())?;
    let mut archive = zip::ZipArchive::new(file).map_err(|e| e.to_string())?;
    for i in 0..archive.len() {
        let mut f = archive.by_index(i).map_err(|e| e.to_string())?;
        let outpath = match f.enclosed_name() {
            Some(p) => dest_dir.join(p),
            None => continue,
        };
        let is_dir = f.name().ends_with('/') || f.name().ends_with('\\');
        if is_dir {
            ensure_dir(&outpath)?;
        } else {
            if let Some(parent) = outpath.parent() {
                ensure_dir(parent)?;
            }
            let mut outfile = fs::File::create(&outpath).map_err(|e| e.to_string())?;
            std::io::copy(&mut f, &mut outfile).map_err(|e| e.to_string())?;
            // macOS and Linux editors ship executables (engine, Zig, GCC):
            // keep the mode bits stored in the archive.
            #[cfg(unix)]
            if let Some(mode) = f.unix_mode() {
                use std::os::unix::fs::PermissionsExt;
                fs::set_permissions(&outpath, fs::Permissions::from_mode(mode & 0o7777))
                    .map_err(|e| e.to_string())?;
            }
        }
    }
    Ok(())
}

fn find_engine_exe_in(root: &Path) -> Option<PathBuf> {
    // Fast path: editor installs place the engine next to the version folder.
    for name in ["MipsyncEngine.exe", "MipsyncEngine"] {
        let p = root.join(name);
        if p.is_file() {
            return Some(p);
        }
    }

    // Slow path: legacy/odd layouts. Keep depth small to avoid UI stalls.
    let names = ["MipsyncEngine.exe", "MipsyncEngine"];
    for entry in walkdir::WalkDir::new(root)
        .max_depth(2)
        .follow_links(false)
        .into_iter()
        .filter_map(Result::ok)
    {
        if !entry.file_type().is_file() {
            continue;
        }
        let file_name = entry.file_name().to_string_lossy();
        if names.iter().any(|n| file_name.eq_ignore_ascii_case(n)) {
            return Some(entry.path().to_path_buf());
        }
    }
    None
}
