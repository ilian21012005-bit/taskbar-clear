# TaskbarClear

[FR](README.md) | **EN**

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Build](https://github.com/ilian21012005-bit/taskbar-clear/actions/workflows/build.yml/badge.svg)](https://github.com/ilian21012005-bit/taskbar-clear/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/ilian21012005-bit/taskbar-clear?label=release)](https://github.com/ilian21012005-bit/taskbar-clear/releases/latest)
[![Windows 11](https://img.shields.io/badge/Windows-11%20(22H2%2B)-0078D4)](https://www.microsoft.com/windows)

**100% transparent** taskbar (Clear mode) on **Windows 11**, without TranslucentTB or Windhawk.

> **One-liner**: `git clone https://github.com/ilian21012005-bit/taskbar-clear && cd taskbar-clear && .\setup.ps1 -Silent`

- **Zero resident process** — ~200 ms injection at logon, then exit
- **No global hook** on windows / games — small DLL in `explorer.exe` only
- **Optional**: `visual-clean` profile (animations OFF, HKCU registry)

> **Warning**: DLL injection technique into Explorer (unofficial Microsoft API). Read [SECURITY.md](SECURITY.md) before installing.

![TaskbarClear on Windows 11 25H2 — transparent taskbar, desktop wallpaper visible](docs/assets/clear-desktop-win11.png)

*Screenshot: build **26200** (25H2), Clear mode — [report an incompatibility](https://github.com/ilian21012005-bit/taskbar-clear/issues/new/choose)*

## Prerequisites

| Item | Detail |
|------|--------|
| OS | Windows 11, build **22621+** (22H2+) |
| Privileges | Standard user (admin **only** for the Defender exclusion) |
| Antivirus | Frequent false positive on `inject-once.exe` — see below |

## Installation (recommended)

```powershell
git clone https://github.com/ilian21012005-bit/taskbar-clear.git
cd taskbar-clear
.\setup.ps1
# or without prompts: .\setup.ps1 -Silent
```

The script:

1. Checks the OS and binaries
2. Offers the Defender exclusion (strongly recommended)
3. Installs the logon (+5 s) and unlock (+5 s) tasks
4. Applies Clear immediately

Detailed guide: **[docs/INSTALL.md](docs/INSTALL.md)** · Troubleshooting: **[docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md)**

### Defender step (important)

Windows Defender may flag `inject-once.exe` as a trojan (`Bearfoos.A!ml`) and **block auto-start**:

```powershell
.\add-defender-exclusion.ps1   # admin, once
```

### Manual installation

```powershell
.\add-defender-exclusion.ps1    # admin
.\install-task.ps1
.\apply.cmd
```

## Uninstall

```powershell
.\uninstall-all.ps1 -RestartExplorer
```

With visual effects restored (if `visual-clean` was installed):

```powershell
.\uninstall-all.ps1 -RestartExplorer -RestoreVisualDefaults
```

## Verify everything works

```powershell
.\scripts\verify-installation.ps1
.\scripts\verify-checksums.ps1
```

Logon log: `%LOCALAPPDATA%\transparent-taskbar\inject-at-logon.log`

**Documentation**: [docs/README.md](docs/README.md) (hub) · [FAQ](docs/FAQ.md)

## How it works

![TaskbarClear architecture — Logon/Unlock, inject-once.exe, InitializeXamlDiagnosticsEx, TaskbarClear.dll XAML TAP, exit](docs/assets/architecture.svg)

```text
Logon/Unlock (+5 s) → inject-once.exe --logon → LoadLibraryW(TaskbarClear.dll) → exit
                                                          ↓
                                     explorer.exe (InitializeXamlDiagnosticsEx / TAP)
                                                          ↓
                            BackgroundFill / BackgroundStroke → Opacity 0 / Transparent
```

On Win11 25H2, `SetWindowCompositionAttribute` alone is no longer enough (opaque XAML taskbar).

## visual-clean profile (optional)

Registry tweaks with **no resident process**:

```powershell
.\visual-clean\apply-visual-clean.ps1
.\visual-clean\install-visual-clean-task.ps1
```

Restore: `.\visual-clean\restore-visual-clean.ps1`

## Build from source

Prerequisites: **VS 2022 Build Tools** (C++ + Windows SDK).

```powershell
.\native\build.ps1
.\scripts\update-checksums.ps1
.\apply.cmd
```

## Repository structure

| Path | Role |
|------|------|
| `setup.ps1` | Guided installation |
| `bin/` | Precompiled binaries + `CHECKSUMS.sha256` |
| `install-task.ps1` / `inject-once.exe --logon` | Auto-start (`apply-at-logon.ps1` kept for compatibility) |
| `visual-clean/` | Visual performance profile |
| `scripts/` | Installation / checksum verification |
| `native/` | C++ sources |

## Limitations

- If **Explorer restarts**, re-run `apply.cmd` (or wait for session unlock)
- Clear only (no dynamic blur/acrylic)
- May break after a major Windows update
- Unofficial Microsoft API

## Documentation

| Link | Topic |
|------|-------|
| [docs/README.md](docs/README.md) | Documentation hub |
| [docs/INSTALL.md](docs/INSTALL.md) | Installation / updates |
| [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | Troubleshooting |
| [docs/FAQ.md](docs/FAQ.md) | FPS, Defender, conflicts |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Windows builds |
| [docs/RELATED_PROJECTS.md](docs/RELATED_PROJECTS.md) | Ecosystem |
| [SECURITY.md](SECURITY.md) | Security, checksums |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Contributing |
| [ROADMAP.md](ROADMAP.md) | Roadmap |

## Credits

- TAP / injection: derived from [w11-theming-suite](https://github.com/decarvalhoe/w11-theming-suite) (MIT)
- TAP reliability inspiration: [TranslucentTB](https://github.com/TranslucentTB/TranslucentTB) (ExplorerTAP)
- Third-party attributions: [NOTICE.md](NOTICE.md) · [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

## License

MIT — see [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).
