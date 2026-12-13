# Changelog

Format base sur [Keep a Changelog](https://keepachangelog.com/fr/1.1.0/).

## [Unreleased]

## [1.3.0] - 2026-12-13

### Added

- Mode `--logon` natif dans `inject-once.exe` : les taches `TransparentTaskbar-Once` (logon `+5 s`) et `TransparentTaskbar-Unlock` (`+5 s`) executent l'injecteur directement sans lancer PowerShell, avec detection O(1) via event noyau (`Local\TaskbarClear_Loaded_<pid>`) et backoff exponentiel (`50-500 ms`)
- Suite de property tests C++ et PowerShell (`tests/cpp/property_tests.cpp`, `tests/ps/PropertyTests.ps1`) executee en CI sous MSVC `/W4 /WX` avec verification `dumpbin /imports` et `/exports`

### Changed

- Suppression des exports IPC inutilises (`SetTaskbar*`, `GetTaskbarTAPVersion`), du suivi `m_taskbars` et de `native/build.cmd` ; DLL Release allegee (`21.5 Ko`, zero I/O disque)
- Mutualisation des helpers PowerShell dans `scripts/lib.ps1` et `visual-clean/visual-clean-core.ps1`, et synchronisation des binaires `bin\` + `CHECKSUMS.sha256`

### Fixed

- Sync init TAP fiable sans `WH_CALLWNDPROC` (signal sur `SetSite` + `IxdeAttemptCtx` refcounte sans stack-UAF), `SRWLOCK` + `E_POINTER` COM dans `TaskbarClear.dll`
- `inject-once.exe` : enumeration dynamique des modules (`EnumProcessModules` sans depassement de pile), resolution canonique via `GetFinalPathNameByHandleW`, `VirtualFreeEx` conditionne a `WAIT_OBJECT_0` et verification x64 `HMODULE`
- Scripts : echappement XML complet de la tache unlock, `Test-SubPath` strict avec `\`, verification `CHECKSUMS.sha256` anti-manifeste vide, correction double installation `install-all.ps1`, message explicite si une ancienne tache admin bloque `install-task.ps1` / `uninstall-task.ps1`, sauvegarde/restauration complete des 23 cles `visual-clean` et `SPI_SETANIMATION` valide

## [1.2.2] - 2026-10-15

### Added

- Hub [docs/README.md](docs/README.md), [INSTALL.md](docs/INSTALL.md), [TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md)
- FAQ enrichie, table documentation README

### Changed

- README : liens doc, limitations a jour (unlock)

## [1.2.1] - 2026-10-15

### Added

- Hook init TAP (`WH_CALLWNDPROC`) retire apres IXDE — fiabilite boot type TranslucentTB
- Capture README, issues templates, [docs/FAQ.md](docs/FAQ.md), [social-preview.svg](docs/assets/social-preview.svg)

### Changed

- README one-liner, topics GitHub, description repo

## [1.2.0] - 2026-10-15

### Added

- `docs/RELATED_PROJECTS.md`, `ROADMAP.md`, `RELEASING.md`
- Retry logon, `install-all.ps1`, `docs/COMPATIBILITY.md`, badges README
- Declencheur **deverrouillage session**, `setup.ps1 -Silent`, `scripts/release-github.ps1`

### Changed

- DLL Release : **DebugLog desactive** (`NDEBUG`), timeout IXDE **35 s**
- Binaires sync release, `verify-installation` ignore 267011
- `install-task.ps1` : logon +30 s et unlock +5 s

## [1.1.0] - 2026-10-07

### Added

- Profil `visual-clean/` (animations OFF, registre HKCU)
- `apply-at-logon.ps1`, `add-defender-exclusion.ps1`, `setup.ps1`, scripts checksums
- Documentation publique : SECURITY, CONTRIBUTING, CODE_OF_CONDUCT, CI

### Changed

- Durcissement injecteur ; taches planifiees avec `WorkingDirectory`
- Tache logon +30 s via wrapper PowerShell + journal

### Fixed

- Demarrage auto casse si `apply-at-logon.ps1` absent ou si Defender met en quarantaine l'injecteur

## [1.0.0] - 2026-09-15

### Added

- TaskbarClear.dll (TAP XAML Clear-only)
- inject-once.exe (injection one-shot Explorer)
- Tache planifiee TransparentTaskbar-Once

[Unreleased]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.3.0...HEAD
[1.3.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.2.2...v1.3.0
[1.2.2]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.2.1...v1.2.2
[1.2.1]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.2.0...v1.2.1
[1.2.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.1.0...v1.2.0
[1.1.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/ilian21012005-bit/taskbar-clear/releases/tag/v1.0.0
