# Changelog

All notable changes to now2mix are documented in this file.

## [0.1.5]

- Added official macOS support for both Apple Silicon (`arm64`) and Intel (`x86_64`) as 100% self-contained `.app` bundles.
- Updated now2sdk to 0.2.5 across Linux, Windows, and macOS builds.
- Added `build_macos.sh` with automatic Qt6 detection, `.icns` icon generation, `macdeployqt` bundling, `qt.conf` isolation, and ad-hoc signing.
- Updated GitHub Actions release workflow to build and publish Linux, Windows x64, macOS Apple Silicon (`arm64`), and macOS Intel (`x86_64`) packages automatically.

## [0.1.4]

- Updated now2sdk to 0.2.4 for Linux and Windows builds.
- Migrated audio DSP processing to `LAudioFilter` and enabled audio DSP on all audio-capable inputs.
- Added interlaced input deinterlacing option in channel settings for live and media sources.
- Fixed animated CG and GFX overlays briefly flashing the resting frame before playing their IN transition.
- Hardened channel teardown, audio strip detachment, stream startup handling, and settings dialog window state handling.
- Updated Windows build script to run incremental builds with bounded parallel jobs.

## [0.1.3]

- Updated now2sdk to 0.2.3 for Linux and Windows builds.

## [0.1.2]

### Engine and Teardown Safety
- Fixed project reset and application shutdown teardown order (`projectAboutToReset`, clearing color/layer/output/multiview references before destroying channels, and shutting down the background worker pool).
- Queued `DisplayOutputWindow::closedByUser` handling so window close callbacks do not destroy active display state synchronously inside paint or close events.
- Added full detach and rebind handling in `removeChannel` and `changeChannelSource`.
- Added two-phase `updateMultiviewLifecycle` handling to avoid destroying active multiview instances mid-update.
- Fixed live SRT output bus switching to stop, rebind, and restart cleanly.
- Replaced detached `LSwitcher::setAutoTransition` timing with a cancellable `QVariantAnimation`.
- Made stream startup wait loops non-blocking without pumping user input events.
- Updated AFV and tally state after downstream overlay fade-out completes.

### Background Workers and Input Pipeline
- Replaced detached background threads in `ChannelStrip` with a bounded 4-thread `BgWorkerPool` singleton and explicit shutdown.
- Guarded deferred channel source teardown and UI mutations with `m_sourceGate` and atomic `FirstFrameCueSink` owner detachment.
- Clamped CG and image sequence frame allocations to 1920x1080.
- Added relative path traversal checks in `CgPackage` asset loading and tracked `colorMatchRefChannelId` reliably.

### UI, Scopes, and Dialogs
- Detached all channel preview and scope views on `projectAboutToReset` and detached preview targets on window close.
- Added exit confirmation when closing the application while recording or streaming is active.
- Coalesced autosave writes on an owned worker thread sharing `m_fileWriteMtx` with manual save operations.
- Fixed multiview scope widget dangling pointers and hidden re-attach behavior, and restored `chkContinuousMatch` state persistence.
- Replaced function-local static `QIcon` and `QPixmap` caches with `QPixmapCache` and member instances.
- Guarded async device probe callbacks in `AddInputDialog` and `OutputSettingsDialog` with alive flags and queued dispatch, preventing hardware output config wipes during scans and validating placeholder inputs.

### Crash Handler, Updater, and Packaging
- Made `crashSignalHandler` async-signal-safe and fixed Linux absolute CLI file path filtering on launch.
- Restored updater API endpoint, removed insecure `ignoreSslErrors`, enforced fail-closed SHA-256 verification, and removed blocking `processEvents` during update installation.
- Preserved symlinks during Linux in-place updates via `std::filesystem::read_symlink` and `cp -a --remove-destination`.
- Added automated GitHub Actions release builds for Linux (`.tar.gz`, `.deb`, `.rpm`, `.pkg.tar.zst`) and Windows x64 (`.zip`).

## [0.1.1]

- Added built-in CG / KJ title designer (`.n2mcg`) with animated lower thirds, news crawls, scorebugs, clocks, and package export/import.
- Added interactive WYSIWYG Mixer Scene canvas with drag, resize handles, aspect lock, snapping, wheel scaling, and arrow-key nudging.
- Added custom Input Sequence tabs, card spine collapse, tray minimize, and drag-and-drop reordering.
- Added GPU YCbCr chroma key, luma key, 3D `.cube` LUT, and color grading pipeline with session persistence.
- Added built-in updater, asynchronous media/hardware probing, multi-channel audio routing, and SRT handling.
