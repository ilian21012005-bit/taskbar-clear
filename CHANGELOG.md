# Changelog

Format base sur [Keep a Changelog](https://keepachangelog.com/fr/1.1.0/).

## [Unreleased]

## [1.4.2] - 2026-12-25

### Added

- Documentation et gouvernance OSS : `README.en.md`, `NOTICE.md`, `.github/dependabot.yml`, schema `docs/assets/architecture.svg` et nettoyage de la licence MIT SPDX (`#4`, `#7`)
- Tests de proprietes C++ (`tests/cpp/property_tests.cpp`) et PowerShell (`tests/ps/PropertyTests.ps1`) renforces, verification de parite `CHECKSUMS.sha256` en CI et attestation de provenance (`actions/attest-build-provenance`) dans `.github/workflows/release.yml` (`#4`, `#7`)

### Changed

- Mise a jour des GitHub Actions epinglees (`actions/checkout@v7.0.1`, `actions/upload-artifact@v7.0.2`) (`#5`, `#6`)

### Security

- `inject-once.exe` : verification stricte de l'image cible `%SystemRoot%\explorer.exe` via `QueryFullProcessImageNameW` + `IsTrustedExplorerImagePath` avant toute injection ou relance distante (protege contre reutilisation de PID et spoofing `Shell_TrayWnd`), rejet des reparse points/symlinks sur le dossier et fichier de log, et bornage des arguments `--attempts` (`1..20`) / `--delay-sec` (`0..300`)
- `add-defender-exclusion.ps1` : echappement et guillemets explicites autour du chemin de script sous elevation UAC (`-Verb RunAs`)
- `visual-clean/visual-clean-core.ps1` : liste blanche stricte dans `Invoke-VisualCleanRestore` (bloque toute cle ou type registre hors `Get-VisualCleanRegistrySpec`)
- `scripts/lib.ps1` : rejet des entrees dupliquees dans `CHECKSUMS.sha256`

### Fixed

- `TaskbarClear.dll` : refus de lancer `IxdeWorkerProc` si `GetModuleHandleExW` echoue a epingler `Windows.UI.Xaml.dll` (evite UAF potentiel sur timeout), publication atomique de `status->version`, conservation du vrai code `GetLastError()` sur `GetModuleFileNameW`, et verification de retour `wcscat_s` en build Debug
- `inject-once.exe` : troncature effective des journaux surdimensionnes (`>= 4 Mio`), respect strict de l'acquisition du mutex `Local\TaskbarClear_LogMutex` avant rotation, et tampon `modulePath` etendu a 1024 caracteres
- `.github/workflows/release.yml` & `scripts/release-github.ps1` : release GitHub idempotente (`gh release upload --clobber` si deja existante), suppression de l'interpolation directe `${{ env.ZIP }}` dans `pwsh` au profit de `$env:ZIP`, et verification explicite de `$LASTEXITCODE`
- `visual-clean/install-visual-clean-task.ps1` : ajout de `-Force` sur `Register-ScheduledTask`

## [1.4.1] - 2026-12-16

### Added

- Telemetrie memoire partagee zero I/O (`Local\TaskbarClear_Status_<pid>` via `native/TaskbarClear/TaskbarClearStatus.h`) et export `TaskbarClearRetry` permettant a `inject-once.exe` d'attendre la confirmation TAP reelle, de relancer sans redemarrer `explorer.exe` apres un echec et d'afficher `stage`, `hr`, `firstHr`, `ixdeOk`, `factory`, `site`, `attempts`, `elements`, `matched`, `applied`

### Fixed

- Regression v1.4.0 dans `TaskbarTAPSite::~TaskbarTAPSite()` : suppression de `m_pWatcher->Detach()` qui detachait `VisualTreeWatcher` des que `Windows.UI.Xaml.dll` appelait `site->Release()` immediatement apres `SetSite()` (le detachement explicite reste sur `SetSite(nullptr)`)
- `InitializeXamlDiagnosticsEx` : passage de `L""` au lieu de `nullptr` pour `wszDllXamlDiagnostics` (evite `EINVAL` dans `_o_wcscpy_s` de `Windows.UI.Xaml.dll`)
- Marqueur `Local\TaskbarClear_Loaded_<pid>` desormais cree uniquement apres reussite d'`AdviseVisualTreeChange`, reinitialisation de `g_selfInjectStarted` sur echec, reveil `WM_NULL` etendu a `DesktopWindowContentBridge`/`CoreWindow` et budget timeout porte a `20 s` (`3` timeouts max) ; binaires `bin\` et `CHECKSUMS.sha256` mis a jour et test C++ du cycle `SetSite -> Release` ajoute

## [1.4.0] - 2026-12-15

### Added

- Garde d'architecture x64 vs ARM64/WOW64 (`IsWow64Process2` dans `inject-once.exe` et verification `PROCESSOR_ARCHITEW6432`/`AMD64` dans `setup.ps1`)
- Option `-OnlyIfChanged` sur `visual-clean` (activee sur la tache `VisualClean-Once` au logon pour eviter les ecritures registre et la compilation `Add-Type`/`csc.exe` quand rien n'a change)
- Configuration de build unique `native/build-config.ps1` partagee entre `native/build.ps1`, `.github/workflows/build.yml` et `tests/ps/PropertyTests.ps1`
- Passes automatisees MSVC `/analyze:only /W4 /WX`, AddressSanitizer (`/fsanitize=address`), `actionlint` et verification `dumpbin /headers` des mitigations PE

### Changed

- Binaires autonomes sans dependance `VCRUNTIME140*` / `MSVCP140` (`/MT` + `ucrt.lib` + `/GL /LTCG /OPT:REF /OPT:ICF`), suppression de `stdio` et `/EHsc` sur `TaskbarClear.dll`, hot-path `IsTargetTaskbarRect` O(1) et `GetFileAttributesExW` dans `inject-once.exe`
- Hardening PE complet (`/GS /guard:cf /GUARD:CF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /Brepro /DEBUG:NONE`), exclusion Defender ciblee sur `bin\inject-once.exe` et `bin\TaskbarClear.dll`, epinglage par SHA des GitHub Actions (`persist-credentials: false`, `RELEASE_TAG` via `env:`), validation SemVer des tags de release
- Remplacement atomique de `bin\TaskbarClear.dll` verrouille via `native/obj/` et generation `.lib`/`.exp` hors de `bin/` ; binaires `bin\` et `CHECKSUMS.sha256` mis a jour

### Fixed

- Cycle de vie COM et concurrence dans `TaskbarClear.dll` : `CoInitializeEx`/`CoUninitialize` dans `AdviseVisualTreeThreadProc` et `IxdeWorkerProc`, `UnadviseVisualTreeChange` via machine d'etats atomique (`StateIdle`/`StateAdvised`/`StateDetached`), garde `HMODULE` dans `IxdeAttemptCtx`, fermeture RAII de `g_tapReadyEvent`, budget borne de retry IXDE (`15 s`, max `2` timeouts / `90 s`), protection `LockServer` contre l'underflow, verrou `SRWLOCK` sur `DebugLog`
- `inject-once.exe` : sous-systeme Windows GUI sans flash console (`AttachConsole` en interactif), verification du retour de `GetExitCodeThread`, rotation de log protegee par mutex nomme `Local\TaskbarClear_LogMutex`
- `ApplyClearToRectangle` : degradation gracieuse si `Opacity` ou `Fill` venait a manquer sur un futur build Windows 11
- Scripts PowerShell : appel direct `& schtasks.exe` sans `cmd /c` dans `scripts/lib.ps1`, propagation de code retour `-PassThru` dans `add-defender-exclusion.ps1`, correction build 21H2 (`22000`) dans `docs/COMPATIBILITY.md`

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

[Unreleased]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.4.2...HEAD
[1.4.2]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.4.1...v1.4.2
[1.4.1]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.4.0...v1.4.1
[1.4.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.3.0...v1.4.0
[1.3.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.2.2...v1.3.0
[1.2.2]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.2.1...v1.2.2
[1.2.1]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.2.0...v1.2.1
[1.2.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.1.0...v1.2.0
[1.1.0]: https://github.com/ilian21012005-bit/taskbar-clear/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/ilian21012005-bit/taskbar-clear/releases/tag/v1.0.0
