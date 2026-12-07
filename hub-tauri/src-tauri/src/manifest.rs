use serde::{Deserialize, Serialize};

const OWNER_REPO: &str = "KasaBranca/Mipsync";
const MANIFEST_LATEST_URL: &str =
    "https://github.com/KasaBranca/Mipsync/releases/latest/download/manifest.json";

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Manifest {
    pub schema_version: u32,
    pub generated_at: String,
    pub hub: HubManifest,
    pub editor: EditorManifest,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct HubManifest {
    pub version: String,
    pub asset_name: String,
    pub download_url: String,
    #[serde(default)]
    pub release_notes_url: Option<String>,
    /// Per-platform builds, keyed by `platform_key()`. When absent, the
    /// single `download_url` is the Windows build (manifests before 1.1).
    #[serde(default)]
    pub downloads: std::collections::BTreeMap<String, String>,
}

impl HubManifest {
    pub fn download_for_platform(&self) -> Option<String> {
        platform_download(&self.downloads, &self.download_url)
    }
}

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct EditorManifest {
    pub asset_name: String,
    #[serde(default)]
    pub releases: ReleasesField,
}

#[derive(Clone, Debug, Deserialize, Serialize, Default)]
#[serde(untagged)]
pub enum ReleasesField {
    #[default]
    None,
    One(EditorReleaseEntry),
    Many(Vec<EditorReleaseEntry>),
}

impl ReleasesField {
    pub fn into_vec(self) -> Vec<EditorReleaseEntry> {
        match self {
            ReleasesField::None => Vec::new(),
            ReleasesField::One(v) => vec![v],
            ReleasesField::Many(v) => v,
        }
    }
}

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct EditorReleaseEntry {
    pub version: String,
    pub title: String,
    pub download_url: String,
    #[serde(default)]
    pub published_at: Option<String>,
    #[serde(default)]
    pub downloads: std::collections::BTreeMap<String, String>,
}

impl EditorReleaseEntry {
    /// The build for this machine, or None when the release has none.
    pub fn download_for_platform(&self) -> Option<String> {
        platform_download(&self.downloads, &self.download_url)
    }
}

/// Key of this machine in the manifest's `downloads` maps.
pub fn platform_key() -> &'static str {
    if cfg!(target_os = "windows") {
        "windows-x64"
    } else if cfg!(all(target_os = "macos", target_arch = "aarch64")) {
        "macos-arm64"
    } else if cfg!(target_os = "macos") {
        "macos-x64"
    } else {
        "linux-x64"
    }
}

fn platform_download(
    downloads: &std::collections::BTreeMap<String, String>,
    legacy_windows_url: &str,
) -> Option<String> {
    if let Some(url) = downloads.get(platform_key()) {
        return Some(url.clone());
    }
    // Older manifests list only the Windows zip.
    (cfg!(target_os = "windows") && !legacy_windows_url.is_empty()).then(|| legacy_windows_url.to_string())
}

pub fn fetch_latest() -> Result<Manifest, String> {
    let client = reqwest::blocking::Client::builder()
        .user_agent("mipsync-hub")
        .build()
        .map_err(|e| e.to_string())?;

    let resp = client
        .get(MANIFEST_LATEST_URL)
        .send()
        .map_err(|e| e.to_string())?;

    if !resp.status().is_success() {
        return Err(format!(
            "manifest fetch failed: {} ({})",
            resp.status(),
            MANIFEST_LATEST_URL
        ));
    }

    let bytes = resp.bytes().map_err(|e| e.to_string())?;
    let s = strip_utf8_bom(&bytes);
    serde_json::from_str::<Manifest>(s).map_err(|e| {
        let head = s.chars().take(120).collect::<String>();
        format!("error decoding response body: {e}. head=`{head}`")
    })
}

pub fn repo() -> &'static str {
    OWNER_REPO
}

fn strip_utf8_bom(bytes: &[u8]) -> &str {
    let s = std::str::from_utf8(bytes).unwrap_or("");
    s.strip_prefix('\u{feff}').unwrap_or(s)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn picks_the_build_for_this_platform() {
        let json = r#"{"version":"v1.1.0f1","title":"t","downloadUrl":"https://x/win.zip",
            "downloads":{"windows-x64":"https://x/win.zip","macos-arm64":"https://x/mac.zip"}}"#;
        let entry: EditorReleaseEntry = serde_json::from_str(json).unwrap();
        let url = entry.download_for_platform();
        if cfg!(target_os = "windows") {
            assert_eq!(url.as_deref(), Some("https://x/win.zip"));
        } else if cfg!(all(target_os = "macos", target_arch = "aarch64")) {
            assert_eq!(url.as_deref(), Some("https://x/mac.zip"));
        }
    }

    #[test]
    fn legacy_entries_are_windows_only() {
        let json = r#"{"version":"v1.0.0f1","title":"t","downloadUrl":"https://x/win.zip"}"#;
        let entry: EditorReleaseEntry = serde_json::from_str(json).unwrap();
        assert_eq!(entry.download_for_platform().is_some(), cfg!(target_os = "windows"));
    }
}
