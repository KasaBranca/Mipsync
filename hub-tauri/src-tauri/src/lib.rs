mod github;
mod installer;
mod manifest;
mod paths;
mod ps1_toolchain;
mod project;
mod registry;
mod settings;
mod version;

use project::ProjectInfo;
use registry::Registry;
use serde::Serialize;
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::{SystemTime, UNIX_EPOCH};
use tauri::Manager;

#[cfg(windows)]
fn shell_execute_runas(exe: &Path, args: &str) -> Result<(), String> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Foundation::HINSTANCE;
    use windows_sys::Win32::UI::Shell::ShellExecuteW;

    fn w(s: &std::ffi::OsStr) -> Vec<u16> {
        let mut v: Vec<u16> = s.encode_wide().collect();
        v.push(0);
        v
    }

    let verb = w(std::ffi::OsStr::new("runas"));
    let file = w(exe.as_os_str());
    let params = w(std::ffi::OsStr::new(args));

    let result: HINSTANCE = unsafe {
        ShellExecuteW(
            std::ptr::null_mut(),
            verb.as_ptr(),
            file.as_ptr(),
            params.as_ptr(),
            std::ptr::null(),
            1,
        )
    };

    let code = result as isize;
    if code <= 32 {
        return Err(format!("ShellExecuteW failed: {code}"));
    }
    Ok(())
}

#[cfg(windows)]
fn shell_open_url(url: &str) -> Result<(), String> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Foundation::HINSTANCE;
    use windows_sys::Win32::UI::Shell::ShellExecuteW;

    fn w(value: &std::ffi::OsStr) -> Vec<u16> {
        let mut encoded: Vec<u16> = value.encode_wide().collect();
        encoded.push(0);
        encoded
    }

    let verb = w(std::ffi::OsStr::new("open"));
    let target = w(std::ffi::OsStr::new(url));
    let result: HINSTANCE = unsafe {
        ShellExecuteW(
            std::ptr::null_mut(),
            verb.as_ptr(),
            target.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            1,
        )
    };
    let code = result as isize;
    if code <= 32 {
        return Err(format!("Could not open the default browser (ShellExecuteW: {code})"));
    }
    Ok(())
}

#[tauri::command]
fn open_ko_fi() -> Result<(), String> {
    const KO_FI_URL: &str = "https://ko-fi.com/mipsync";
    #[cfg(windows)]
    {
        shell_open_url(KO_FI_URL)
    }
    #[cfg(target_os = "macos")]
    {
        Command::new("open")
            .arg(KO_FI_URL)
            .spawn()
            .map(|_| ())
            .map_err(|e| format!("Could not open Ko-fi: {e}"))
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        Command::new("xdg-open")
            .arg(KO_FI_URL)
            .spawn()
            .map(|_| ())
            .map_err(|e| format!("Could not open Ko-fi: {e}"))
    }
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct ProjectEntry {
    name: String,
    path: String,
    engine_version: String,
    default_scene: String,
    last_opened: i64,
    valid: bool,
}

#[derive(Serialize)]
struct HubDefaults {
    projects_root: String,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct EditorRelease {
    version: String,
    title: String,
    published_at: String,
    is_prerelease: bool,
    is_draft: bool,
    asset_name: Option<String>,
    download_url: Option<String>,
    size: Option<u64>,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct InstallsState {
    hub_version: String,
    installs_root: String,
    active_version: Option<String>,
    installed: Vec<installer::InstalledEditor>,
    kept_editor_versions: Vec<String>,
    rollback_version: Option<String>,
    psn00bsdk_dir: Option<String>,
    openbios_path: Option<String>,
}

fn semver_is_less(current: &str, latest: &str) -> bool {
    version::is_less(current, latest)
}

fn load_editor_installs() -> Result<(settings::HubSettings, Vec<installer::InstalledEditor>), String> {
    let mut settings = settings::HubSettings::try_load()?;
    settings::migrate_legacy_storage(&mut settings)?;
    let installed = installer::list_installed(&settings)?;
    let active = settings.active_version.as_deref()
        .and_then(installer::canonical_editor_version)
        .filter(|active| installed.iter().any(|e| e.version == *active && e.engine_exe.is_some()))
        .or_else(|| {
            installed.iter().find(|e| e.engine_exe.is_some()).map(|e| e.version.clone())
        });
    if settings.active_version != active {
        settings.active_version = active;
        settings.save()?;
    }
    Ok((settings, installed))
}

fn rollback_editor<'a>(
    active: Option<&str>,
    installed: &'a [installer::InstalledEditor],
) -> Option<&'a str> {
    let active = active?;
    installed.iter().find(|e| {
        e.engine_exe.is_some()
            && !version::is_prerelease(&e.version)
            && semver_is_less(&e.version, active)
    }).map(|e| e.version.as_str())
}

fn load_installs_state() -> Result<InstallsState, String> {
    let (settings, installed) = load_editor_installs()?;
    let rollback_version = rollback_editor(settings.active_version.as_deref(), &installed).map(str::to_owned);
    Ok(InstallsState {
        hub_version: format!("v{}", env!("MIPSYNC_RELEASE_VERSION")),
        installs_root: settings.installs_root_dir().to_string_lossy().into_owned(),
        active_version: settings.active_version,
        installed,
        kept_editor_versions: settings.kept_editor_versions,
        rollback_version,
        psn00bsdk_dir: settings.psn00bsdk_dir.clone(),
        openbios_path: settings.openbios_path.clone(),
    })
}

fn now_unix() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

fn to_entry(p: &ProjectInfo) -> ProjectEntry {
    ProjectEntry {
        name: p.name.clone(),
        path: p.path.clone(),
        engine_version: p.engine_version.clone(),
        default_scene: p.default_scene.clone(),
        last_opened: p.last_opened,
        valid: project::is_valid_dir(&p.path),
    }
}

fn find_engine_exe(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    if let Ok(path) = std::env::var("MIPSYNC_ENGINE") {
        let p = PathBuf::from(&path);
        if p.is_file() {
            return Ok(p);
        }
    }

    #[cfg(debug_assertions)]
    {
        if let Ok(exe) = std::env::current_exe() {
            let dir = exe.parent().unwrap_or(Path::new("."));
            for name in ["MipsyncEngine.exe", "MipsyncEngine"] {
                let candidate = dir.join(name);
                if candidate.is_file() {
                    return Ok(candidate);
                }
            }
        }

        if let Ok(dir) = app.path().resource_dir() {
            for name in ["MipsyncEngine.exe", "MipsyncEngine"] {
                let candidate = dir.join(name);
                if candidate.is_file() {
                    return Ok(candidate);
                }
            }
        }
    }

    #[cfg(debug_assertions)]
    {
        let dev_candidates = [
            PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .join("../../build/src/MipsyncEngine.exe"),
            PathBuf::from(env!("CARGO_MANIFEST_DIR"))
                .join("../../build/src/MipsyncEngine"),
        ];
        for candidate in dev_candidates {
            if candidate.is_file() {
                return Ok(candidate);
            }
        }
    }

    Err(
        "MipsyncEngine executable not found. Build the engine or set MIPSYNC_ENGINE.".into(),
    )
}

fn find_active_engine_exe(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    let settings = settings::HubSettings::load();
    if let Some(active) = settings.active_version.as_ref() {
        if let Some(p) = installer::list_installed(&settings)?
            .into_iter()
            .find(|e| installer::versions_equal(&e.version, active))
            .and_then(|e| e.engine_exe)
        {
            let exe = PathBuf::from(&p);
            if exe.is_file() {
                return Ok(exe);
            }
        }
    }
    find_engine_exe(app)
}

fn find_hub_updater_exe(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    if let Ok(exe) = std::env::current_exe() {
        let dir = exe.parent().unwrap_or(Path::new("."));
        for name in ["MipsyncHubUpdater.exe", "MipsyncHubUpdater"] {
            let candidate = dir.join(name);
            if candidate.is_file() {
                return Ok(candidate);
            }
        }
    }
    if let Ok(dir) = app.path().resource_dir() {
        for name in ["MipsyncHubUpdater.exe", "MipsyncHubUpdater"] {
            let candidate = dir.join(name);
            if candidate.is_file() {
                return Ok(candidate);
            }
        }
    }
    Err("Hub updater executable not found (MipsyncHubUpdater.exe)".into())
}

#[tauri::command]
fn list_projects() -> Result<Vec<ProjectEntry>, String> {
    let list = Registry::load()?;
    Ok(list.iter().map(to_entry).collect())
}

#[tauri::command]
fn get_defaults() -> HubDefaults {
    HubDefaults {
        projects_root: registry::default_projects_root(),
    }
}

#[tauri::command]
fn create_project(name: String, parent_dir: String, engine_version: String) -> Result<ProjectEntry, String> {
    let mut info = project::create(&parent_dir, &name, &engine_version)?;
    info.last_opened = now_unix();
    let mut list = Registry::load()?;
    registry::add_or_update(&mut list, &info);
    Registry::save(&list)?;
    Ok(to_entry(&info))
}

#[tauri::command]
fn add_existing_project(path: String) -> Result<ProjectEntry, String> {
    let info = project::load_from_dir(&path)?;
    let mut list = Registry::load()?;
    registry::add_or_update(&mut list, &info);
    Registry::save(&list)?;
    Ok(to_entry(&info))
}

#[tauri::command]
fn remove_project(path: String) -> Result<(), String> {
    let mut list = Registry::load()?;
    registry::remove(&mut list, &path);
    Registry::save(&list)
}

#[tauri::command]
fn set_project_engine_version(path: String, engine_version: String) -> Result<ProjectEntry, String> {
    let mut info = project::load_from_dir(&path)?;
    info.engine_version = installer::canonical_editor_version(&engine_version)
        .ok_or_else(|| "invalid editor version".to_string())?;
    project::save_to_dir(&info)?;

    let mut list = Registry::load()?;
    registry::add_or_update(&mut list, &info);
    Registry::save(&list)?;

    Ok(to_entry(&info))
}

#[derive(Serialize)]
#[serde(tag = "status", rename_all = "camelCase", rename_all_fields = "camelCase")]
enum OpenProjectResult {
    Opened,
    MissingEditor { version: String, local_editor_available: bool },
}

#[tauri::command]
fn open_project(
    app: tauri::AppHandle,
    path: String,
    use_local_editor: bool,
) -> Result<OpenProjectResult, String> {
    let mut info = project::load_from_dir(&path)?;
    let (hub_settings, installed) = load_editor_installs()?;
    let engine = if use_local_editor {
        find_engine_exe(&app)?
    } else if let Some(engine) = installed.into_iter()
        .find(|e| installer::versions_equal(&e.version, &info.engine_version))
        .and_then(|e| e.engine_exe)
        .map(PathBuf::from)
        .filter(|p| p.is_file())
    {
        engine
    } else {
        return Ok(OpenProjectResult::MissingEditor {
            version: info.engine_version,
            local_editor_available: find_engine_exe(&app).is_ok(),
        });
    };
    info.last_opened = now_unix();
    project::save_to_dir(&info)?;

    let mut list = Registry::load()?;
    registry::add_or_update(&mut list, &info);
    Registry::save(&list)?;

    let mut cmd = Command::new(&engine);
    // If Hub-managed PSn00bSDK is installed, pass it to the editor build pipeline.
    if let Some(sdk) = hub_settings.psn00bsdk_dir {
        cmd.env("PSN00BSDK", sdk);
    }
    if let Some(bios) = hub_settings.openbios_path {
        cmd.env("MIPSYNC_OPENBIOS_PATH", bios);
    }
    let status = cmd
        .arg("--project")
        .arg(&info.path)
        .spawn()
        .map_err(|e| format!("Failed to start engine: {e}"))?;

    drop(status);
    Ok(OpenProjectResult::Opened)
}

/// Opens a registered project's folder outside the Hub.
/// `action`: "explorer" (file manager) or "terminal" (shell in the folder).
#[tauri::command]
fn reveal_project(path: String, action: String) -> Result<(), String> {
    let dir = PathBuf::from(&path);
    if !dir.is_dir() {
        return Err(format!("Project folder not found: {path}"));
    }
    match action.as_str() {
        "explorer" => {
            #[cfg(windows)]
            {
                // explorer.exe exits with 1 even on success; only spawn errors matter.
                Command::new("explorer")
                    .arg(&dir)
                    .spawn()
                    .map(|_| ())
                    .map_err(|e| format!("Could not open Explorer: {e}"))
            }
            #[cfg(target_os = "macos")]
            {
                Command::new("open").arg(&dir).spawn().map(|_| ())
                    .map_err(|e| format!("Could not open Finder: {e}"))
            }
            #[cfg(all(unix, not(target_os = "macos")))]
            {
                Command::new("xdg-open").arg(&dir).spawn().map(|_| ())
                    .map_err(|e| format!("Could not open the file manager: {e}"))
            }
        }
        "terminal" => {
            #[cfg(windows)]
            {
                use std::os::windows::process::CommandExt;
                const CREATE_NEW_CONSOLE: u32 = 0x0000_0010;
                // Prefer Windows Terminal; fall back to a PowerShell console.
                if Command::new("wt.exe").arg("-d").arg(&dir).spawn().is_ok() {
                    return Ok(());
                }
                Command::new("powershell.exe")
                    .arg("-NoExit")
                    .current_dir(&dir)
                    .creation_flags(CREATE_NEW_CONSOLE)
                    .spawn()
                    .map(|_| ())
                    .map_err(|e| format!("Could not open a terminal: {e}"))
            }
            #[cfg(target_os = "macos")]
            {
                Command::new("open").args(["-a", "Terminal"]).arg(&dir).spawn().map(|_| ())
                    .map_err(|e| format!("Could not open Terminal: {e}"))
            }
            #[cfg(all(unix, not(target_os = "macos")))]
            {
                Command::new("x-terminal-emulator").current_dir(&dir).spawn().map(|_| ())
                    .map_err(|e| format!("Could not open a terminal: {e}"))
            }
        }
        other => Err(format!("Unknown reveal action: {other}")),
    }
}

#[tauri::command]
fn list_editor_releases() -> Result<Vec<EditorRelease>, String> {
    let m = manifest::fetch_latest()?;
    let mut out = Vec::new();

    for r in m.editor.releases.into_vec() {
        // Hide tags like v0.1.1-hubtest from editor list.
        if r.version.contains('-') {
            continue;
        }
        // Keep the calendar-era install history alongside formal releases.
        if !version::is_editor_release(&r.version) {
            continue;
        }
        // Releases without a build for this OS cannot be installed here.
        let Some(url) = r.download_for_platform() else { continue };
        out.push(EditorRelease {
            version: r.version.clone(),
            title: r.title.clone(),
            published_at: r.published_at.unwrap_or_default(),
            is_prerelease: version::is_prerelease(&r.version),
            is_draft: false,
            asset_name: url.rsplit('/').next().map(str::to_string),
            download_url: Some(url),
            size: None,
        });
    }
    Ok(out)
}

#[tauri::command]
fn get_installs_state() -> Result<InstallsState, String> {
    load_installs_state()
}

#[tauri::command]
fn set_active_editor(version: Option<String>) -> Result<InstallsState, String> {
    let (mut settings, installed) = load_editor_installs()?;
    settings.active_version = version.map(|requested| {
        installed.into_iter()
            .find(|e| e.engine_exe.is_some() && installer::versions_equal(&e.version, &requested))
            .map(|e| e.version)
            .ok_or_else(|| format!("Editor {requested} is not installed"))
    }).transpose()?;
    settings.save()?;
    load_installs_state()
}

#[tauri::command]
fn install_editor_release(version: String, make_active: bool) -> Result<InstallsState, String> {
    let (mut settings, installed) = load_editor_installs()?;
    let canonical = installer::canonical_editor_version(&version).ok_or("Invalid editor version")?;
    if !installed.iter().any(|e| e.version == canonical && e.engine_exe.is_some()) {
        let entry = manifest::fetch_latest()?.editor.releases.into_vec().into_iter()
            .find(|r| version::is_editor_release(&r.version) && installer::versions_equal(&r.version, &canonical))
            .ok_or_else(|| format!("Editor {canonical} is unavailable in the release feed"))?;
        let url = entry.download_for_platform()
            .ok_or_else(|| format!("Editor {canonical} has no build for this OS"))?;
        installer::install_from_url(&settings, &canonical, &url)?;
    }
    if make_active || settings.active_version.is_none() {
        settings.active_version = Some(canonical);
        settings.save()?;
    }
    load_installs_state()
}

fn protected_editor_versions(
    settings: &settings::HubSettings,
    installed: &[installer::InstalledEditor],
) -> Result<BTreeMap<String, String>, String> {
    let mut protected = BTreeMap::new();
    if let Some(active) = &settings.active_version {
        protected.insert(active.clone(), "it is the active editor".into());
    }
    if let Some(rollback) = rollback_editor(settings.active_version.as_deref(), installed) {
        protected.insert(rollback.into(), "it is kept for rollback".into());
    }
    for kept in &settings.kept_editor_versions {
        if let Some(version) = installer::canonical_editor_version(kept) {
            protected.entry(version).or_insert_with(|| "you marked it to keep".into());
        }
    }
    for registered in Registry::load_for_cleanup()? {
        let project = project::load_from_dir(&registered.path).unwrap_or(registered);
        if let Some(version) = installer::canonical_editor_version(&project.engine_version) {
            protected.entry(version).or_insert_with(|| format!("'{}' uses it", project.name));
        }
    }
    Ok(protected)
}

#[tauri::command]
fn set_editor_kept(version: String, keep: bool) -> Result<InstallsState, String> {
    let (mut settings, installed) = load_editor_installs()?;
    let version = installed.into_iter()
        .find(|e| installer::versions_equal(&e.version, &version))
        .map(|e| e.version)
        .ok_or("Editor is not installed")?;
    settings.kept_editor_versions.retain(|v| !installer::versions_equal(v, &version));
    if keep {
        settings.kept_editor_versions.push(version);
    }
    settings.save()?;
    load_installs_state()
}

#[tauri::command]
fn uninstall_editor_release(version: String) -> Result<InstallsState, String> {
    let (mut settings, _) = load_editor_installs()?;
    let version = installer::canonical_editor_version(&version).ok_or("Invalid editor version")?;
    installer::uninstall_version(&settings, &version)?;
    if settings.kept_editor_versions.iter().any(|v| installer::versions_equal(v, &version)) {
        settings.kept_editor_versions.retain(|v| !installer::versions_equal(v, &version));
        settings.save()?;
    }
    load_installs_state()
}

#[derive(Serialize)]
struct EditorCleanupCandidate {
    version: String,
    bytes: u64,
}

#[tauri::command]
fn get_editor_cleanup_candidates() -> Result<Vec<EditorCleanupCandidate>, String> {
    let (settings, installed) = load_editor_installs()?;
    let protected = protected_editor_versions(&settings, &installed)?;
    installed.into_iter().filter(|e| !protected.contains_key(&e.version))
        .map(|e| {
            let bytes = installer::installed_version_bytes(&settings, &e.version)?;
            Ok(EditorCleanupCandidate { version: e.version, bytes })
        }).collect()
}

#[derive(Serialize)]
struct EditorCleanupResult {
    removed: Vec<String>,
    failures: Vec<String>,
    installs: InstallsState,
}

#[tauri::command]
fn cleanup_editor_installs(versions: Vec<String>) -> Result<EditorCleanupResult, String> {
    let (settings, installed) = load_editor_installs()?;
    let protected = protected_editor_versions(&settings, &installed)?;
    let mut removed = Vec::new();
    let mut failures = Vec::new();
    for editor in installed.into_iter().filter(|e| versions.contains(&e.version)) {
        let version = editor.version;
        if let Some(reason) = protected.get(&version) {
            failures.push(format!("Kept {version} because {reason}."));
            continue;
        }
        match installer::uninstall_version(&settings, &version) {
            Ok(()) => removed.push(version),
            Err(e) => failures.push(format!("Could not uninstall {version}. {e}")),
        }
    }
    Ok(EditorCleanupResult { removed, failures, installs: load_installs_state()? })
}

#[tauri::command]
fn get_ps1_toolchain_state() -> Result<ps1_toolchain::ToolchainState, String> {
    let settings = settings::HubSettings::load();
    Ok(ps1_toolchain::get_state(&settings))
}

#[tauri::command]
fn install_ps1_toolchain() -> Result<ps1_toolchain::ToolchainState, String> {
    let mut settings = settings::HubSettings::load();
    settings::migrate_legacy_storage(&mut settings)?;
    ps1_toolchain::install(&mut settings)
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct BiosState {
    openbios_path: Option<String>,
    openbios_valid: bool,
}

#[tauri::command]
fn get_bios_state() -> Result<BiosState, String> {
    let settings = settings::HubSettings::load();
    let valid = settings
        .openbios_path
        .as_ref()
        .map(|p| Path::new(p).is_file())
        .unwrap_or(false);
    Ok(BiosState {
        openbios_path: settings.openbios_path,
        openbios_valid: valid,
    })
}

#[tauri::command]
fn set_openbios_path(path: Option<String>) -> Result<BiosState, String> {
    let mut s = settings::HubSettings::load();
    let trimmed = path
        .map(|p| p.trim().to_string())
        .filter(|p| !p.is_empty());
    s.openbios_path = trimmed;
    s.save()?;
    get_bios_state()
}

#[tauri::command]
fn launch_editor(app: tauri::AppHandle) -> Result<(), String> {
    let engine = find_active_engine_exe(&app)?;
    let mut cmd = Command::new(&engine);
    let hub_settings = settings::HubSettings::load();
    if let Some(sdk) = hub_settings.psn00bsdk_dir {
        cmd.env("PSN00BSDK", sdk);
    }
    if let Some(bios) = hub_settings.openbios_path {
        cmd.env("MIPSYNC_OPENBIOS_PATH", bios);
    }
    cmd.spawn()
        .map_err(|e| format!("Failed to start engine: {e}"))?;
    Ok(())
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct HubUpdateInfo {
    current_version: String,
    latest_version: String,
    asset_name: Option<String>,
    download_url: Option<String>,
    is_update_available: bool,
}

#[tauri::command]
fn check_hub_update() -> Result<HubUpdateInfo, String> {
    let current = env!("MIPSYNC_RELEASE_VERSION").to_string();
    let current_version = format!("v{current}");
    let m = manifest::fetch_latest()?;
    let latest_version = m.hub.version.clone();

    // Self-update replaces a Windows install; other platforms update by hand.
    let download_url = if cfg!(target_os = "windows") { m.hub.download_for_platform() } else { None };
    let is_update_available = download_url.is_some() && semver_is_less(&current, &latest_version);

    Ok(HubUpdateInfo {
        current_version,
        latest_version,
        asset_name: download_url.as_deref().and_then(|u| u.rsplit('/').next()).map(str::to_string),
        download_url,
        is_update_available,
    })
}

#[tauri::command]
fn update_hub(app: tauri::AppHandle) -> Result<(), String> {
    let info = check_hub_update()?;
    if !info.is_update_available {
        return Err("The Hub is already up to date".into());
    }
    let url = info
        .download_url
        .ok_or_else(|| "no hub update asset in latest release".to_string())?;

    // Download to temp
    let tmp_dir = std::env::temp_dir().join("mipsync-hub-update");
    let _ = std::fs::remove_dir_all(&tmp_dir);
    std::fs::create_dir_all(&tmp_dir).map_err(|e| e.to_string())?;
    let download_path = tmp_dir.join("hub_update.zip");

    // reuse installer downloader
    let client = reqwest::blocking::Client::builder()
        .user_agent("mipsync-hub")
        .build()
        .map_err(|e| e.to_string())?;
    let mut resp = client.get(url).send().map_err(|e| e.to_string())?;
    if !resp.status().is_success() {
        return Err(format!("download failed: {}", resp.status()));
    }
    let mut out = std::fs::File::create(&download_path).map_err(|e| e.to_string())?;
    std::io::copy(&mut resp, &mut out).map_err(|e| e.to_string())?;

    // Extract and find new hub exe
    let file = std::fs::File::open(&download_path).map_err(|e| e.to_string())?;
    let mut archive = zip::ZipArchive::new(file).map_err(|e| e.to_string())?;
    for i in 0..archive.len() {
        let mut f = archive.by_index(i).map_err(|e| e.to_string())?;
        let outpath = match f.enclosed_name() {
            Some(p) => tmp_dir.join(p),
            None => continue,
        };
        if f.name().ends_with('/') {
            std::fs::create_dir_all(&outpath).map_err(|e| e.to_string())?;
        } else {
            if let Some(parent) = outpath.parent() {
                std::fs::create_dir_all(parent).map_err(|e| e.to_string())?;
            }
            let mut outfile = std::fs::File::create(&outpath).map_err(|e| e.to_string())?;
            std::io::copy(&mut f, &mut outfile).map_err(|e| e.to_string())?;
        }
    }

    let new_hub = walkdir::WalkDir::new(&tmp_dir)
        .max_depth(4)
        .into_iter()
        .filter_map(Result::ok)
        .find(|e| {
            e.file_type().is_file()
                && e.file_name().to_string_lossy().eq_ignore_ascii_case("MipsyncHub.exe")
        })
        .map(|e| e.path().to_path_buf())
        .ok_or_else(|| "MipsyncHub.exe not found in update zip".to_string())?;

    let current_hub = std::env::current_exe().map_err(|e| e.to_string())?;
    let updater = find_hub_updater_exe(&app)?;

    // Run updater, then quit this app.
    #[cfg(windows)]
    {
        // UAC prompt if needed (e.g. installed under Program Files).
        let args = format!(
            "\"{}\" \"{}\" 1",
            new_hub.to_string_lossy(),
            current_hub.to_string_lossy()
        );
        shell_execute_runas(&updater, &args)
            .map_err(|e| format!("Failed to start updater: {e}"))?;
    }
    #[cfg(not(windows))]
    {
        Command::new(&updater)
            .arg(new_hub)
            .arg(current_hub)
            .arg("1")
            .spawn()
            .map_err(|e| format!("Failed to start updater: {e}"))?;
    }

    app.exit(0);
    Ok(())
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .invoke_handler(tauri::generate_handler![
            list_projects,
            get_defaults,
            create_project,
            add_existing_project,
            remove_project,
            set_project_engine_version,
            open_project,
            reveal_project,
            list_editor_releases,
            get_installs_state,
            install_editor_release,
            uninstall_editor_release,
            set_editor_kept,
            get_editor_cleanup_candidates,
            cleanup_editor_installs,
            set_active_editor,
            launch_editor,
            get_ps1_toolchain_state,
            install_ps1_toolchain,
            get_bios_state,
            set_openbios_path,
            check_hub_update,
            update_hub,
            open_ko_fi,
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
