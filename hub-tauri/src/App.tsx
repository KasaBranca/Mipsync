import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { canonicalEditorVersion, compareVersions } from "./version";
import {
  addExistingProject,
  cleanupEditorInstalls,
  createProject,
  getDefaults,
  getEditorCleanupCandidates,
  getInstallsState,
  installEditorRelease,
  listProjects,
  listEditorReleases,
  checkHubUpdate,
  getPs1ToolchainState,
  installPs1Toolchain,
  getBiosState,
  setOpenbiosPath,
  pickFile,
  updateHub,
  openProject,
  revealProject,
  openKoFi,
  pickFolder,
  removeProject,
  setProjectEngineVersion,
  setActiveEditor,
  setEditorKept,
  uninstallEditorRelease,
  type EditorCleanupCandidate,
  type EditorRelease,
  type BiosState,
  type HubUpdateInfo,
  type InstallsState,
  type Ps1ToolchainState,
  type ProjectEntry,
} from "./api";

type ModalKind = "new" | "add" | null;
type Tab = "projects" | "installs";
type MissingEditor = {
  path: string;
  projectName: string;
  version: string;
  localEditorAvailable: boolean;
};

function versionsEqual(a: string | null | undefined, b: string | null | undefined): boolean {
  if (!a || !b) return false;
  const av = canonicalEditorVersion(a), bv = canonicalEditorVersion(b);
  return av !== null && av === bv;
}

function latestEditorReleaseFrom(releases: EditorRelease[]): EditorRelease | null {
  const candidates = releases.filter((r) => !r.isDraft && !r.isPrerelease && r.downloadUrl);
  if (!candidates.length) return null;
  return candidates.reduce((latest, current) =>
    compareVersions(current.version, latest.version) > 0 ? current : latest
  );
}

function formatStorageSize(bytes: number): string {
  if (bytes >= 1024 ** 3) return `${(bytes / 1024 ** 3).toFixed(2)} GiB`;
  if (bytes >= 1024 ** 2) return `${(bytes / 1024 ** 2).toFixed(1)} MiB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${bytes} B`;
}

function formatRelative(ts: number): string {
  if (!ts) return "—";
  const now = Date.now() / 1000;
  const diff = now - ts;
  const days = Math.floor(diff / 86400);
  const ago = (count: number, unit: string) => `${count} ${unit}${count === 1 ? "" : "s"} ago`;
  if (days < 1) return "Today";
  if (days < 30) return ago(days, "day");
  if (days < 365) return ago(Math.floor(days / 30), "month");
  return ago(Math.floor(days / 365), "year");
}

function basename(p: string): string {
  const s = p.replace(/\\/g, "/");
  const parts = s.split("/");
  return parts[parts.length - 1] || p;
}

const LAST_NEW_PROJECT_LOCATION_KEY = "mipsync.lastNewProjectLocation";

function readLastNewProjectLocation(): string {
  try {
    return localStorage.getItem(LAST_NEW_PROJECT_LOCATION_KEY)?.trim() ?? "";
  } catch {
    return "";
  }
}

function writeLastNewProjectLocation(location: string) {
  const trimmed = location.trim();
  if (!trimmed) return;
  try {
    localStorage.setItem(LAST_NEW_PROJECT_LOCATION_KEY, trimmed);
  } catch {
    // Ignore storage failures; the Hub can still create projects normally.
  }
}

function preferredNewProjectLocation(defaultLocation: string): string {
  return readLastNewProjectLocation() || defaultLocation;
}

// Same artwork as resources/icons/ui in the editor.
const ICONS = {
  folder: ["M3 7a2 2 0 0 1 2-2h4.2l2 2.5H19a2 2 0 0 1 2 2V17a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"],
  installs: ["M14.5 5.5l4 4", "M12.5 7.5l4 4-9 9-4-4z", "M13 4l2-1.5 6.5 6.5L20 11"],
  learn: ["M12 21a9 9 0 1 0 0-18 9 9 0 0 0 0 18z", "M9.5 9.5a2.5 2.5 0 1 1 3.4 2.3c-.6.3-.9.7-.9 1.4v.3", "M12 16.8v.1"],
  search: ["M16.5 10.5a6 6 0 1 1-12 0 6 6 0 0 1 12 0z", "M15 15l5 5"],
  plus: ["M12 5v14M5 12h14"],
  refresh: ["M4.5 12a7.5 7.5 0 1 0 2.2-5.3", "M4.5 4.5v3.8h3.8"],
};

function Icon({ name }: { name: keyof typeof ICONS }) {
  return (
    <svg className="icon" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
      {ICONS[name].map((d) => <path key={d} d={d} />)}
    </svg>
  );
}

type SmoothSelectOption = {
  value: string;
  label: string;
};

function SmoothSelect({
  value,
  options,
  onChange,
  disabled = false,
  id,
  ariaLabel,
  className = "",
}: {
  value: string;
  options: SmoothSelectOption[];
  onChange: (value: string) => void;
  disabled?: boolean;
  id?: string;
  ariaLabel?: string;
  className?: string;
}) {
  const [open, setOpen] = useState(false);
  const rootRef = useRef<HTMLDivElement>(null);
  const selected = options.find((option) => option.value === value) ?? options[0];

  useEffect(() => {
    if (!open) return;
    const closeOutside = (event: PointerEvent) => {
      if (!rootRef.current?.contains(event.target as Node)) setOpen(false);
    };
    window.addEventListener("pointerdown", closeOutside);
    return () => window.removeEventListener("pointerdown", closeOutside);
  }, [open]);

  useEffect(() => {
    if (disabled) setOpen(false);
  }, [disabled]);

  const moveSelection = (direction: 1 | -1) => {
    if (!options.length) return;
    const current = Math.max(0, options.findIndex((option) => option.value === value));
    const next = (current + direction + options.length) % options.length;
    onChange(options[next].value);
  };

  return (
    <div
      ref={rootRef}
      className={`smooth-select ${open ? "open" : ""} ${className}`}
      onClick={(event) => event.stopPropagation()}
      onDoubleClick={(event) => event.stopPropagation()}
    >
      <button
        id={id}
        type="button"
        className="smooth-select-trigger"
        disabled={disabled}
        aria-label={ariaLabel}
        aria-haspopup="listbox"
        aria-expanded={open}
        onClick={() => setOpen((current) => !current)}
        onKeyDown={(event) => {
          if (event.key === "Escape") setOpen(false);
          if (event.key === "ArrowDown") {
            event.preventDefault();
            setOpen(true);
            moveSelection(1);
          }
          if (event.key === "ArrowUp") {
            event.preventDefault();
            setOpen(true);
            moveSelection(-1);
          }
        }}
      >
        <span>{selected?.label ?? "—"}</span>
        <span className="smooth-select-chevron" aria-hidden="true">
          <svg viewBox="0 0 16 16" focusable="false">
            <path d="M4 6.25 8 10l4-3.75" />
          </svg>
        </span>
      </button>
      <div className="smooth-select-menu" role="listbox" aria-hidden={!open}>
        {options.map((option) => (
          <button
            key={option.value}
            type="button"
            role="option"
            aria-selected={option.value === value}
            className={`smooth-select-option ${option.value === value ? "selected" : ""}`}
            tabIndex={open ? 0 : -1}
            onClick={() => {
              onChange(option.value);
              setOpen(false);
            }}
          >
            <span>{option.label}</span>
            {option.value === value && <span className="smooth-select-check" aria-hidden="true">●</span>}
          </button>
        ))}
      </div>
    </div>
  );
}

type ProjectMenuItem = {
  label: string;
  onSelect: () => void;
  danger?: boolean;
  disabled?: boolean;
  separatorBefore?: boolean;
};

/** Kebab ("…") menu for a project row. Clicks never reach the row itself. */
function ProjectMenu({ items, label }: { items: ProjectMenuItem[]; label: string }) {
  const [open, setOpen] = useState(false);
  const rootRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    if (!open) return;
    const closeOutside = (event: PointerEvent) => {
      if (!rootRef.current?.contains(event.target as Node)) setOpen(false);
    };
    const closeOnEscape = (event: KeyboardEvent) => {
      if (event.key === "Escape") setOpen(false);
    };
    window.addEventListener("pointerdown", closeOutside);
    window.addEventListener("keydown", closeOnEscape);
    return () => {
      window.removeEventListener("pointerdown", closeOutside);
      window.removeEventListener("keydown", closeOnEscape);
    };
  }, [open]);

  return (
    <div
      ref={rootRef}
      className={`project-menu ${open ? "open" : ""}`}
      onClick={(event) => event.stopPropagation()}
      onDoubleClick={(event) => event.stopPropagation()}
      onKeyDown={(event) => event.stopPropagation()}
    >
      <button
        type="button"
        className="project-menu-trigger"
        aria-label={label}
        aria-haspopup="menu"
        aria-expanded={open}
        onClick={() => setOpen((current) => !current)}
      >
        <svg viewBox="0 0 16 16" aria-hidden="true" focusable="false">
          <circle cx="3" cy="8" r="1.4" />
          <circle cx="8" cy="8" r="1.4" />
          <circle cx="13" cy="8" r="1.4" />
        </svg>
      </button>
      <div className="project-menu-list" role="menu" aria-hidden={!open}>
        {items.map((item) => (
          <div key={item.label} className="project-menu-group">
            {item.separatorBefore && <div className="project-menu-separator" role="separator" />}
            <button
              type="button"
              role="menuitem"
              className={`project-menu-item ${item.danger ? "danger" : ""}`}
              disabled={item.disabled}
              tabIndex={open ? 0 : -1}
              onClick={() => {
                setOpen(false);
                item.onSelect();
              }}
            >
              {item.label}
            </button>
          </div>
        ))}
      </div>
    </div>
  );
}

export default function App() {
  const [projects, setProjects] = useState<ProjectEntry[]>([]);
  const [search, setSearch] = useState("");
  const [modal, setModal] = useState<ModalKind>(null);
  const [tab, setTab] = useState<Tab>("projects");
  const [error, setError] = useState("");
  const [loading, setLoading] = useState(true);

  const [newName, setNewName] = useState("MyGame");
  const [newLocation, setNewLocation] = useState("");
  const [defaultProjectsRoot, setDefaultProjectsRoot] = useState("");
  const [newEngineVersion, setNewEngineVersion] = useState<string>("");
  const [addPath, setAddPath] = useState("");

  const [releases, setReleases] = useState<EditorRelease[]>([]);
  const [installs, setInstalls] = useState<InstallsState | null>(null);
  const [editorAction, setEditorAction] = useState<{ installing?: string } | null>(null);
  const [hubUpdate, setHubUpdate] = useState<HubUpdateInfo | null>(null);
  const [updatingHub, setUpdatingHub] = useState(false);
  const [showUpdateToast, setShowUpdateToast] = useState(true);
  const [ps1Toolchain, setPs1Toolchain] = useState<Ps1ToolchainState | null>(null);
  const [installingPs1Toolchain, setInstallingPs1Toolchain] = useState(false);
  const [bios, setBios] = useState<BiosState | null>(null);
  const [missingEditor, setMissingEditor] = useState<MissingEditor | null>(null);
  const [replacementVersion, setReplacementVersion] = useState("");
  const [openingProject, setOpeningProject] = useState(false);
  const [cleanupCandidates, setCleanupCandidates] = useState<EditorCleanupCandidate[] | null>(null);
  const [cleanupBusy, setCleanupBusy] = useState(false);
  const [cleanupStatus, setCleanupStatus] = useState("");

  const latestEditorRelease = useMemo(
    () => latestEditorReleaseFrom(releases),
    [releases]
  );
  const hasHubUpdate = !!hubUpdate?.isUpdateAvailable;
  const editorUpdate = installs && latestEditorRelease &&
    (!installs.activeVersion || compareVersions(latestEditorRelease.version, installs.activeVersion) > 0)
    ? latestEditorRelease : null;
  const hasEditorUpdate = !!editorUpdate;
  const editorBusy = !!editorAction || cleanupBusy;

  const availableProjectVersions = useMemo(() => {
    return (installs?.installed ?? []).filter((entry) => entry.engineExe).map((entry) => entry.version);
  }, [installs]);

  const refresh = useCallback(async () => {
    setProjects(await listProjects());
  }, []);

  const refreshInstalls = useCallback(async () => {
    const state = await getInstallsState();
    setInstalls(state);
    return state;
  }, []);

  const refreshInstallDetails = useCallback(async () => {
    await Promise.all([
      refreshInstalls(),
      listEditorReleases().then(setReleases),
      checkHubUpdate().then(setHubUpdate),
      getPs1ToolchainState().then(setPs1Toolchain),
      getBiosState().then(setBios),
    ]);
  }, [refreshInstalls]);

  useEffect(() => {
    (async () => {
      try {
        const defaults = await getDefaults();
        setDefaultProjectsRoot(defaults.projectsRoot);
        setNewLocation(preferredNewProjectLocation(defaults.projectsRoot));
        await refresh();
        void refreshInstallDetails().catch(() => {});
      } catch (e) {
        setError(String(e));
      } finally {
        setLoading(false);
      }
    })();
  }, [refresh, refreshInstallDetails]);

  useEffect(() => {
    if (tab !== "installs") return;
    setError("");
    void refreshInstallDetails().catch((e) => setError(String(e)));
  }, [tab, refreshInstallDetails]);

  useEffect(() => {
    let disposed = false;
    let unlisten: (() => void) | undefined;
    (async () => {
      const win = getCurrentWindow();
      unlisten = await win.onFocusChanged(({ payload: focused }) => {
        if (focused && !disposed) {
          void Promise.all([
            refreshInstalls(),
            checkHubUpdate().then(setHubUpdate),
            getPs1ToolchainState().then(setPs1Toolchain),
            getBiosState().then(setBios),
          ]).catch(() => {});
        }
      });
    })();
    return () => {
      disposed = true;
      unlisten?.();
    };
  }, [refreshInstalls]);

  const handleHubUpdate = async () => {
    setError("");
    setUpdatingHub(true);
    try {
      await updateHub();
    } catch (e) {
      setError(String(e));
    } finally {
      setUpdatingHub(false);
    }
  };

  const updateToast =
    showUpdateToast && (hasEditorUpdate || hasHubUpdate) ? (
      <div className="toast">
        <div className="toast-title">
          Updates available
          <button
            type="button"
            className="toast-close"
            onClick={() => setShowUpdateToast(false)}
            aria-label="Dismiss"
          >
            ×
          </button>
        </div>
        <div className="toast-body">
          {hasEditorUpdate && (
            <div>
              <strong>Editor</strong> has a new release.
            </div>
          )}
          {hasHubUpdate && (
            <div>
              <strong>Hub</strong> update is available.
            </div>
          )}
        </div>
        <div className="toast-actions">
          <button
            type="button"
            className="btn btn-secondary"
            onClick={() => setTab("installs")}
          >
            Open Installs
          </button>
          {hasHubUpdate && (
            <button
              type="button"
              className="btn btn-primary"
              disabled={!hubUpdate?.downloadUrl || updatingHub}
              onClick={handleHubUpdate}
            >
              {updatingHub ? "Updating…" : "Update Hub"}
            </button>
          )}
        </div>
      </div>
    ) : null;

  const filtered = useMemo(() => {
    const q = search.trim().toLowerCase();
    return projects
      .filter(
        (p) =>
          !q ||
          p.name.toLowerCase().includes(q) ||
          p.path.toLowerCase().includes(q)
      )
      .sort((a, b) => b.lastOpened - a.lastOpened);
  }, [projects, search]);

  const openProjectNow = async (path: string, projectName: string, useLocalEditor = false) => {
    const result = await openProject(path, useLocalEditor);
    if (result.status === "missingEditor") {
      const { version, localEditorAvailable } = result;
      setMissingEditor({ path, projectName, version, localEditorAvailable });
      setReplacementVersion(installs?.activeVersion ?? availableProjectVersions[0] ?? "");
    } else {
      setMissingEditor(null);
      await refresh();
    }
  };

  const handleOpen = async (p: ProjectEntry) => {
    if (!p.valid) return;
    setError("");
    try {
      await openProjectNow(p.path, p.name);
    } catch (e) {
      setError(String(e));
    }
  };

  const handleMissingEditor = async (action: "reinstall" | "replace" | "local") => {
    if (!missingEditor) return;
    const { path, projectName, version } = missingEditor;
    setError("");
    setOpeningProject(true);
    try {
      if (action === "reinstall") {
        setInstalls(await installEditorRelease(version));
      } else if (action === "replace") {
        const updated = await setProjectEngineVersion(path, replacementVersion);
        setProjects((prev) => prev.map((p) => (p.path === path ? updated : p)));
      }
      await openProjectNow(path, projectName, action === "local");
    } catch (e) {
      setError(String(e));
    } finally {
      setOpeningProject(false);
    }
  };

  const handleProjectVersionChange = async (projectPath: string, engineVersion: string) => {
    setError("");
    try {
      const updated = await setProjectEngineVersion(projectPath, engineVersion);
      setProjects((prev) => prev.map((p) => (p.path === projectPath ? updated : p)));
    } catch (e) {
      setError(String(e));
    }
  };

  const handleCreate = async () => {
    setError("");
    try {
      const created = await createProject(
        newName.trim(),
        newLocation,
        newEngineVersion || "0.1.0"
      );
      writeLastNewProjectLocation(newLocation);
      setModal(null);
      await refresh();
      await openProjectNow(created.path, created.name);
    } catch (e) {
      setError(String(e));
    }
  };

  const handleAdd = async () => {
    setError("");
    try {
      await addExistingProject(addPath.trim());
      setModal(null);
      setAddPath("");
      await refresh();
    } catch (e) {
      setError(String(e));
    }
  };

  const handleRemove = async (path: string) => {
    setError("");
    try {
      await removeProject(path);
      await refresh();
    } catch (err) {
      setError(String(err));
    }
  };

  const handleReveal = async (path: string, action: "explorer" | "terminal") => {
    setError("");
    try {
      await revealProject(path, action);
    } catch (err) {
      setError(String(err));
    }
  };

  const handleCopyPath = async (path: string) => {
    setError("");
    try {
      await navigator.clipboard.writeText(path);
    } catch (err) {
      setError(`Could not copy the path: ${String(err)}`);
    }
  };

  const runEditorAction = async (action: () => Promise<InstallsState>, installing?: string) => {
    setError("");
    setCleanupStatus("");
    setEditorAction({ installing });
    try {
      setInstalls(await action());
    } catch (e) {
      setError(String(e));
    } finally {
      setEditorAction(null);
    }
  };

  const reviewEditorCleanup = async () => {
    setError("");
    setCleanupStatus("");
    setCleanupBusy(true);
    try {
      setCleanupCandidates(await getEditorCleanupCandidates());
    } catch (e) {
      setError(String(e));
    } finally {
      setCleanupBusy(false);
    }
  };

  const confirmEditorCleanup = async () => {
    if (!cleanupCandidates?.length) return;
    setError("");
    setCleanupBusy(true);
    try {
      const result = await cleanupEditorInstalls(cleanupCandidates.map((candidate) => candidate.version));
      setInstalls(result.installs);
      setCleanupCandidates(null);
      if (result.removed.length) setCleanupStatus(`Uninstalled ${result.removed.join(", ")}.`);
      if (result.failures.length) setError(result.failures.join("\n"));
    } catch (e) {
      setError(String(e));
    } finally {
      setCleanupBusy(false);
    }
  };

  const missingVersion = canonicalEditorVersion(missingEditor?.version);
  const canReinstall = missingVersion && !missingVersion.startsWith("v0.") &&
    (!releases.length || releases.some((release) => release.downloadUrl && versionsEqual(release.version, missingVersion)));

  const isPs1ToolchainInstalled = Boolean(
    ps1Toolchain?.installed || installs?.psn00bsdkDir
  );

  return (
    <div className="app">
      <aside className="sidebar">
        <div className="brand">
          {/* The Mipsync mark on a 5×5 grid, drawn in the text colour. */}
          <svg className="brand-mark" viewBox="0 0 5 5" aria-hidden="true">
            <path d="M0 0h2v1H1v4H0zM2 1h1v4H2zM3 0h1v1H3zM4 1h1v4H4z" />
          </svg>
          <div className="brand-title">
            <strong>Mipsync</strong>
            <span>Hub</span>
          </div>
        </div>
        <nav className="nav">
          <button
            type="button"
            className={`nav-item ${tab === "projects" ? "active" : ""}`}
            onClick={() => setTab("projects")}
          >
            <Icon name="folder" />
            Projects
          </button>
          <button
            type="button"
            className={`nav-item ${tab === "installs" ? "active" : ""}`}
            onClick={() => setTab("installs")}
          >
            <Icon name="installs" />
            Installs
            {(hasEditorUpdate || hasHubUpdate) && <span className="nav-badge" />}
          </button>
          <button type="button" className="nav-item" disabled>
            <Icon name="learn" />
            Learn
          </button>
        </nav>
        <section className="support-card" aria-label="Support Mipsync development">
          <div className="support-card-heading">
            <span className="support-card-heart" aria-hidden="true">♥</span>
            <strong>Support Mipsync</strong>
          </div>
          <p>Help fund engine development and PS1 hardware testing.</p>
          <button
            type="button"
            className="support-card-button"
            onClick={async () => {
              setError("");
              try {
                await openKoFi();
              } catch (e) {
                setError(`Could not open Ko-fi: ${String(e)}`);
              }
            }}
          >
            Open Ko-fi <span aria-hidden="true">↗</span>
          </button>
        </section>
        <div className="sidebar-footer">
          <span>Version</span>
          <span className="mono">{installs?.hubVersion ?? "—"}</span>
        </div>
      </aside>

      <main className="main">
        {tab === "projects" ? (
          <>
            <header className="header">
              <h1>Projects</h1>
              <div className="toolbar">
                <div className="search">
                  <Icon name="search" />
                  <input
                    type="search"
                    placeholder="Search projects"
                    value={search}
                    onChange={(e) => setSearch(e.target.value)}
                  />
                </div>
                <div className="toolbar-spacer" />
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={() => {
                    setError("");
                    setModal("add");
                  }}
                >
                  Add existing
                </button>
                <button
                  type="button"
                  className="btn btn-primary"
                  onClick={() => {
                    setError("");
                    setNewLocation(preferredNewProjectLocation(defaultProjectsRoot));
                    setNewEngineVersion(installs?.activeVersion ?? availableProjectVersions[0] ?? "");
                    setModal("new");
                  }}
                >
                  <Icon name="plus" />
                  New project
                </button>
              </div>
            </header>

            <section className="content">
              {updateToast}
              {loading ? (
                <div className="empty">Loading…</div>
              ) : filtered.length === 0 ? (
                <div className="empty">
                  <strong>
                    {projects.length === 0 ? "No projects yet" : "No matches"}
                  </strong>
                  <p>
                    {projects.length === 0
                      ? "Create a project to get started."
                      : "Try a different search term."}
                  </p>
                </div>
              ) : (
                <div className="project-grid">
                  <div className="project-head" aria-hidden="true">
                    <span>Name</span>
                    <span>Editor</span>
                    <span>Last opened</span>
                  </div>
                  {filtered.map((p) => (
                    <article
                      key={p.path}
                      className={`project-row ${p.valid ? "" : "invalid"}`}
                      onClick={() => {
                        if (p.valid) handleOpen(p);
                      }}
                      role="button"
                      tabIndex={0}
                      aria-disabled={!p.valid}
                      title={p.valid ? `Open ${p.name}` : "Project folder is missing"}
                      onKeyDown={(e) => {
                        if (e.target !== e.currentTarget) return;
                        if ((e.key === "Enter" || e.key === " ") && p.valid) {
                          e.preventDefault();
                          handleOpen(p);
                        }
                      }}
                    >
                      <div className="project-tile"><Icon name="folder" /></div>
                      <div className="project-info">
                      <div className="project-name">
                        {!p.valid && (
                          <span className="badge-warn" title="Missing folder">
                            !
                          </span>
                        )}
                        <span className="project-name-text" title={p.name}>
                          {p.name}
                        </span>
                      </div>
                      <div className="project-path" title={p.path}>{p.path}</div>
                      </div>
                      <div className="project-engine">
                        <SmoothSelect
                          className="select mono"
                          value={canonicalEditorVersion(p.engineVersion) ?? p.engineVersion}
                          onChange={(value) => handleProjectVersionChange(p.path, value)}
                          ariaLabel="Editor version"
                          options={[
                            ...(!availableProjectVersions.some((v) => versionsEqual(v, p.engineVersion))
                              ? [{ value: p.engineVersion, label: canonicalEditorVersion(p.engineVersion) ?? p.engineVersion }]
                              : []),
                            ...availableProjectVersions.map((version) => ({ value: version, label: version })),
                          ]}
                        />
                      </div>
                      <div className="project-meta">
                        {formatRelative(p.lastOpened)}
                      </div>
                      <div className="project-actions">
                        <ProjectMenu
                          label={`More actions for ${p.name}`}
                          items={[
                            {
                              label: navigator.platform.startsWith("Mac") ? "Show in Finder" : "Show in Explorer",
                              disabled: !p.valid,
                              onSelect: () => handleReveal(p.path, "explorer"),
                            },
                            {
                              label: "Open in Terminal",
                              disabled: !p.valid,
                              onSelect: () => handleReveal(p.path, "terminal"),
                            },
                            {
                              label: "Copy Path",
                              onSelect: () => handleCopyPath(p.path),
                            },
                            {
                              label: "Remove from List",
                              danger: true,
                              separatorBefore: true,
                              onSelect: () => handleRemove(p.path),
                            },
                          ]}
                        />
                      </div>
                    </article>
                  ))}
                </div>
              )}
              {error && <p className="error">{error}</p>}
            </section>
          </>
        ) : (
          <>
            <header className="header">
              <h1>Installs</h1>
              <div className="toolbar">
                <div className="toolbar-spacer" />
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={async () => {
                    setError("");
                    try {
                      await refreshInstallDetails();
                    } catch (e) {
                      setError(String(e));
                    }
                  }}
                >
                  <Icon name="refresh" />
                  Refresh
                </button>
              </div>
            </header>

            <section className="content">
              {updateToast}

              <div className="install-info">
                <div>
                  <div className="muted">Installs folder</div>
                  <div className="mono">{installs?.installsRoot ?? "—"}</div>
                </div>
                <div className="editor-update">
                  <div>
                    <div className="muted">Active editor</div>
                    <div className="mono">{installs?.activeVersion ?? "—"}</div>
                    {editorUpdate && <div className="hint">Latest stable: {editorUpdate.version}</div>}
                  </div>
                  {editorUpdate && (
                    <button
                      type="button"
                      className="btn btn-primary"
                      disabled={editorBusy}
                      onClick={() => runEditorAction(
                        () => installEditorRelease(editorUpdate.version, true),
                        editorUpdate.version,
                      )}
                    >
                      {versionsEqual(editorAction?.installing, editorUpdate.version)
                        ? "Updating…"
                        : installs?.activeVersion ? "Update Editor" : "Install Editor"}
                    </button>
                  )}
                </div>
              </div>

              <div className="install-section-header">
                <h2 className="section-title">Installed</h2>
                {!!installs?.installed.length && (
                  <button
                    type="button"
                    className="btn btn-secondary"
                    disabled={editorBusy}
                    onClick={reviewEditorCleanup}
                  >
                    {cleanupBusy ? "Checking…" : "Clean up unused versions"}
                  </button>
                )}
              </div>
              {cleanupStatus && <p className="hint" role="status">{cleanupStatus}</p>}
              {error && <p className="error install-error" role="alert">{error}</p>}
              {installs?.installed?.length ? (
                <div className="install-grid install-versions">
                  {installs.installed.map((e) => {
                    const active = versionsEqual(installs.activeVersion, e.version);
                    const rollback = versionsEqual(installs.rollbackVersion, e.version);
                    const kept = installs.keptEditorVersions.some((version) => versionsEqual(version, e.version));
                    const usedByProject = projects.some((project) => versionsEqual(project.engineVersion, e.version));
                    const retention = [
                      active && "This is the active editor.",
                      rollback && "This version is kept for rollback.",
                      kept && "You marked this version to keep.",
                      usedByProject && "A registered project uses this version.",
                    ].filter(Boolean).join("\n");
                    return (
                      <article key={e.version} className="install-row">
                        <div className="install-title">
                          <strong>{e.version}</strong>
                          {active && <span className="badge-active">ACTIVE</span>}
                          {rollback && <span className="muted">Rollback</span>}
                          {kept && <span className="muted">Kept</span>}
                        </div>
                        <div className="install-sub">
                          <div className="mono ellipsis">
                            {e.engineExe ? basename(e.engineExe) : "(missing exe)"}
                          </div>
                          <div className="muted mono ellipsis">{e.rootDir}</div>
                        </div>
                        <div className="install-actions">
                          <button
                            type="button"
                            className="btn btn-secondary"
                            disabled={editorBusy || active || !e.engineExe}
                            onClick={() => runEditorAction(() => setActiveEditor(e.version))}
                          >
                            Set active
                          </button>
                          <button
                            type="button"
                            className="btn btn-ghost"
                            disabled={editorBusy}
                            onClick={() => runEditorAction(() => setEditorKept(e.version, !kept))}
                          >
                            {kept ? "Stop keeping" : "Keep"}
                          </button>
                          <button
                            type="button"
                            className="btn btn-ghost"
                            disabled={editorBusy}
                            onClick={() => {
                              const question = `Uninstall editor ${e.version}?`;
                              if (!confirm(retention ? `${retention}\n\n${question}` : question)) return;
                              void runEditorAction(() => uninstallEditorRelease(e.version));
                            }}
                          >
                            Uninstall
                          </button>
                        </div>
                      </article>
                    );
                  })}
                </div>
              ) : (
                <div className="empty">
                  <strong>No installs</strong>
                  <p>Install a version from Releases below.</p>
                </div>
              )}

              <h2 className="section-title">PS1 Toolchain</h2>
              <div className="install-grid">
                <article className="install-row">
                  <div className="install-title">
                    <strong>PSn00bSDK</strong>
                    {isPs1ToolchainInstalled ? (
                      <span className="muted">installed</span>
                    ) : (
                      <span className="badge-warn">not installed</span>
                    )}
                  </div>
                  <div className="install-sub">
                    <div className="muted">
                      Root:{" "}
                      <span className="mono">
                        {ps1Toolchain?.rootDir ?? installs?.psn00bsdkDir ?? "—"}
                      </span>
                      {ps1Toolchain?.version ? (
                        <>
                          {" "}
                          • <span className="mono">{ps1Toolchain.version}</span>
                        </>
                      ) : null}
                    </div>
                  </div>
                  <div className="install-actions">
                    <button
                      type="button"
                      className={`btn ${isPs1ToolchainInstalled ? "btn-secondary" : "btn-primary"}`}
                      disabled={isPs1ToolchainInstalled || installingPs1Toolchain}
                      onClick={async () => {
                        setError("");
                        setInstallingPs1Toolchain(true);
                        try {
                          const state = await installPs1Toolchain();
                          setPs1Toolchain(state);
                          await refreshInstalls();
                        } catch (e) {
                          setError(String(e));
                        } finally {
                          setInstallingPs1Toolchain(false);
                        }
                      }}
                    >
                      {isPs1ToolchainInstalled
                        ? "Installed"
                        : installingPs1Toolchain
                          ? "Installing…"
                          : "Install PSn00bSDK"}
                    </button>
                  </div>
                </article>
              </div>

              <h2 className="section-title">PS1 BIOS</h2>
              <div className="install-grid">
                <article className="install-row">
                  <div className="install-title">
                    <strong>OpenBIOS</strong>
                    {bios?.openbiosValid ? (
                      <span className="muted">configured</span>
                    ) : (
                      <span className="badge-warn">no file (PCSX-Redux: built-in)</span>
                    )}
                  </div>
                  <div className="install-sub">
                    <div className="muted">
                      Default BIOS. PCSX-Redux ships OpenBIOS internally — no file
                      required. For DuckStation and other emulators that need an external
                      BIOS file, point Mipsync at an <span className="mono">openbios.bin</span>{" "}
                      extracted from a PCSX-Redux build.
                    </div>
                    <div className="muted" style={{ marginTop: 4 }}>
                      Path:{" "}
                      <span className="mono">
                        {bios?.openbiosPath ?? "— (using emulator's built-in if available)"}
                      </span>
                    </div>
                  </div>
                  <div className="install-actions">
                    <button
                      type="button"
                      className="btn btn-primary"
                      onClick={async () => {
                        setError("");
                        try {
                          const picked = await pickFile("Select openbios.bin", [
                            { name: "PS1 BIOS", extensions: ["bin", "rom"] },
                            { name: "All files", extensions: ["*"] },
                          ]);
                          if (!picked) return;
                          const state = await setOpenbiosPath(picked);
                          setBios(state);
                          await refreshInstalls();
                        } catch (e) {
                          setError(String(e));
                        }
                      }}
                    >
                      {bios?.openbiosValid ? "Replace openbios.bin…" : "Set openbios.bin…"}
                    </button>
                    {bios?.openbiosPath ? (
                      <button
                        type="button"
                        className="btn"
                        onClick={async () => {
                          setError("");
                          try {
                            const state = await setOpenbiosPath(null);
                            setBios(state);
                            await refreshInstalls();
                          } catch (e) {
                            setError(String(e));
                          }
                        }}
                      >
                        Clear
                      </button>
                    ) : null}
                  </div>
                </article>
              </div>
              <div className="hint" style={{ marginTop: 8 }}>
                User-specified retail BIOS (e.g. SCPH-xxxx) can still be set per-editor in
                Build Settings → PS1 → BIOS override. The override takes priority over OpenBIOS.
              </div>

              <h2 className="section-title">Hub</h2>
              <div className="install-grid">
                <article className="install-row">
                  <div className="install-title">
                    <strong>Mipsync Hub</strong>
                    {hasHubUpdate ? (
                      <span className="badge-warn">update available</span>
                    ) : hubUpdate ? (
                      <span className="muted">up to date</span>
                    ) : null}
                  </div>
                  <div className="install-sub">
                    <div className="muted">
                      Installed:{" "}
                      <span className="mono">{hubUpdate?.currentVersion ?? installs?.hubVersion ?? "—"}</span>
                      {" · "}
                      Latest:{" "}
                      <span className="mono">{hubUpdate?.latestVersion ?? "—"}</span>
                      {hubUpdate?.assetName ? (
                        <>
                          {" "}
                          • <span className="mono">{hubUpdate.assetName}</span>
                        </>
                      ) : null}
                    </div>
                  </div>
                  <div className="install-actions">
                    <button
                      type="button"
                      className="btn btn-primary"
                      disabled={
                        !hubUpdate?.isUpdateAvailable ||
                        updatingHub ||
                        !hubUpdate.downloadUrl
                      }
                      onClick={handleHubUpdate}
                    >
                      {updatingHub ? "Updating…" : "Update Hub"}
                    </button>
                  </div>
                </article>
              </div>

              <h2 className="section-title">Releases (GitHub)</h2>
              {releases.length ? (
                <div className="install-grid install-versions">
                  {releases.map((r) => {
                    const canInstall = !!r.downloadUrl;
                    const isInstalling = versionsEqual(editorAction?.installing, r.version);
                    const already =
                      installs?.installed.some((entry) => entry.engineExe && versionsEqual(entry.version, r.version));
                    const active = versionsEqual(installs?.activeVersion, r.version);
                    return (
                      <article key={r.version} className="install-row">
                        <div className="install-title">
                          <strong>{r.title}</strong>
                          <span className="muted mono">{r.version}</span>
                          {r.isPrerelease && <span className="badge-warn">pre</span>}
                          {r.isDraft && <span className="badge-warn">draft</span>}
                        </div>
                        <div className="install-sub">
                          <div className="muted">
                            {r.assetName
                              ? `asset: ${r.assetName}`
                              : "no windows zip asset"}
                          </div>
                        </div>
                        <div className="install-actions">
                          {already ? (
                            <button
                              type="button"
                              className="btn btn-secondary"
                              disabled={editorBusy || active}
                              onClick={() => runEditorAction(() => setActiveEditor(r.version))}
                            >
                              {active ? "Active" : "Set active"}
                            </button>
                          ) : (
                            <button
                              type="button"
                              className="btn btn-primary"
                              disabled={!canInstall || editorBusy}
                              onClick={() => runEditorAction(() => installEditorRelease(r.version), r.version)}
                            >
                              {isInstalling ? "Installing…" : "Install"}
                            </button>
                          )}
                        </div>
                      </article>
                    );
                  })}
                </div>
              ) : (
                <div className="empty">
                  <strong>No releases found</strong>
                  <p>
                    Publish a `manifest.json` to the latest Release
                    (latest/download/manifest.json), and include Windows editor zips.
                  </p>
                </div>
              )}
            </section>
          </>
        )}
      </main>

      {modal === "new" && (
        <div
          className="modal-backdrop"
          onClick={() => setModal(null)}
          role="presentation"
        >
          <div
            className="modal"
            onClick={(e) => e.stopPropagation()}
            role="dialog"
          >
            <h2>New project</h2>
            <p>Create a Mipsync Engine project with a default scene.</p>
            <div className="field">
              <label htmlFor="name">Project name</label>
              <input
                id="name"
                value={newName}
                onChange={(e) => setNewName(e.target.value)}
              />
            </div>
            <div className="field">
              <label htmlFor="engine">Editor version</label>
              <SmoothSelect
                id="engine"
                value={newEngineVersion}
                onChange={setNewEngineVersion}
                disabled={!availableProjectVersions.length}
                options={(availableProjectVersions.length ? availableProjectVersions : ["v0.1.0"]).map(
                  (version) => ({
                    value: version,
                    label: `${version}${versionsEqual(installs?.activeVersion, version) ? " (active)" : ""}`,
                  })
                )}
              />
              {!installs?.installed?.length && (
                <div className="hint">
                  No installed editors yet. Install one in Installs tab.
                </div>
              )}
            </div>
            <div className="field">
              <label htmlFor="loc">Location</label>
              <div className="field-row">
                <input
                  id="loc"
                  value={newLocation}
                  onChange={(e) => setNewLocation(e.target.value)}
                />
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={async () => {
                    const picked = await pickFolder("Choose parent folder");
                    if (picked) setNewLocation(picked);
                  }}
                >
                  Browse
                </button>
              </div>
            </div>
            {error && <p className="error">{error}</p>}
            <div className="modal-actions">
              <button
                type="button"
                className="btn btn-secondary"
                onClick={() => setModal(null)}
              >
                Cancel
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={handleCreate}
              >
                Create &amp; open
              </button>
            </div>
          </div>
        </div>
      )}

      {modal === "add" && (
        <div
          className="modal-backdrop"
          onClick={() => setModal(null)}
          role="presentation"
        >
          <div
            className="modal"
            onClick={(e) => e.stopPropagation()}
            role="dialog"
          >
            <h2>Add existing project</h2>
            <p>Folder must contain a nostalty.project file.</p>
            <div className="field">
              <label htmlFor="add">Project folder</label>
              <div className="field-row">
                <input
                  id="add"
                  value={addPath}
                  onChange={(e) => setAddPath(e.target.value)}
                />
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={async () => {
                    const picked = await pickFolder("Select project folder");
                    if (picked) setAddPath(picked);
                  }}
                >
                  Browse
                </button>
              </div>
            </div>
            {error && <p className="error">{error}</p>}
            <div className="modal-actions">
              <button
                type="button"
                className="btn btn-secondary"
                onClick={() => setModal(null)}
              >
                Cancel
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={handleAdd}
              >
                Add
              </button>
            </div>
          </div>
        </div>
      )}

      {missingEditor && (
        <div
          className="modal-backdrop"
          onClick={() => {
            if (!openingProject) setMissingEditor(null);
          }}
          role="presentation"
        >
          <div
            className="modal"
            onClick={(e) => e.stopPropagation()}
            role="dialog"
            aria-modal="true"
            aria-labelledby="missing-editor-title"
          >
            <h2 id="missing-editor-title">Editor version missing</h2>
            <p>
              {missingEditor.projectName} uses <span className="mono">{missingVersion ?? missingEditor.version}</span>.
              Install that version or choose an installed editor for this project.
            </p>
            {availableProjectVersions.length > 0 && (
              <div className="field">
                <label htmlFor="replacement-version">Choose another version</label>
                <SmoothSelect
                  id="replacement-version"
                  value={replacementVersion}
                  onChange={setReplacementVersion}
                  disabled={openingProject}
                  options={availableProjectVersions.map((version) => ({ value: version, label: version }))}
                />
              </div>
            )}
            {error && <p className="error">{error}</p>}
            <div className="modal-actions wrapping-actions">
              <button
                type="button"
                className="btn btn-secondary"
                disabled={openingProject}
                onClick={() => setMissingEditor(null)}
              >
                Cancel
              </button>
              {missingEditor.localEditorAvailable && (
                <button
                  type="button"
                  className="btn btn-secondary"
                  disabled={openingProject}
                  onClick={() => handleMissingEditor("local")}
                >
                  Open with local editor
                </button>
              )}
              {availableProjectVersions.length > 0 ? (
                <button
                  type="button"
                  className={`btn ${canReinstall ? "btn-secondary" : "btn-primary"}`}
                  disabled={openingProject || !availableProjectVersions.includes(replacementVersion)}
                  onClick={() => handleMissingEditor("replace")}
                >
                  Use selected version
                </button>
              ) : !canReinstall && (
                <button
                  type="button"
                  className="btn btn-secondary"
                  disabled={openingProject}
                  onClick={() => {
                    setMissingEditor(null);
                    setTab("installs");
                  }}
                >
                  Open Installs
                </button>
              )}
              {canReinstall && (
                <button
                  type="button"
                  className="btn btn-primary"
                  disabled={openingProject}
                  onClick={() => handleMissingEditor("reinstall")}
                >
                  {openingProject ? "Opening…" : "Reinstall and open"}
                </button>
              )}
            </div>
          </div>
        </div>
      )}

      {cleanupCandidates && (
        <div
          className="modal-backdrop"
          onClick={() => {
            if (!cleanupBusy) setCleanupCandidates(null);
          }}
          role="presentation"
        >
          <div
            className="modal"
            onClick={(e) => e.stopPropagation()}
            role="dialog"
            aria-modal="true"
            aria-labelledby="cleanup-title"
          >
            <h2 id="cleanup-title">Clean up unused versions</h2>
            {cleanupCandidates.length ? (
              <>
                <p>
                  Uninstall these editor versions to free about{" "}
                  <strong>{formatStorageSize(cleanupCandidates.reduce((total, entry) => total + entry.bytes, 0))}</strong>.
                </p>
                <ul className="cleanup-list">
                  {cleanupCandidates.map((entry) => (
                    <li key={entry.version}>
                      <span className="mono">{entry.version}</span>
                      <span className="muted">{formatStorageSize(entry.bytes)}</span>
                    </li>
                  ))}
                </ul>
              </>
            ) : (
              <p>All installed editor versions are being kept.</p>
            )}
            {error && <p className="error">{error}</p>}
            <div className="modal-actions">
              <button
                type="button"
                className="btn btn-secondary"
                disabled={cleanupBusy}
                onClick={() => setCleanupCandidates(null)}
              >
                {cleanupCandidates.length ? "Cancel" : "Close"}
              </button>
              {!!cleanupCandidates.length && (
                <button
                  type="button"
                  className="btn btn-primary"
                  disabled={cleanupBusy}
                  onClick={confirmEditorCleanup}
                >
                  {cleanupBusy ? "Uninstalling…" : "Uninstall listed versions"}
                </button>
              )}
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
