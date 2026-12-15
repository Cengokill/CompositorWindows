# Working on Compositor for Windows

Read this file before changing code, tests, documentation, or UI. Then read `README.md`, `PROGRESS.md`, and the files relevant to the task. Consult `KNOWN-ISSUES.md` and `VALIDATION.md` when the task concerns a release or a recorded failure. Read only the subsystem code and documentation relevant to the task. Current code and tests take precedence over dated descriptions in this file.

This file guides implementation. It is not a second progress log or a specification of every subsystem. A newer explicit user instruction takes precedence. Do not infer Windows functionality from a Mac pull request, screenshot, or release note without checking the Windows implementation.

This is an independent Windows preview based on Robbie Tilton's Compositor. Keep the upstream pin in `dependencies.lock.json` accurate. Preserve original attribution and licenses. Staying aligned with upstream is the maintenance intent; do not claim that newer Mac features or full parity are already verified.

The code itself is the implementation reference. Read and link to it instead of writing a second description of its behavior. Documentation should explain user workflows, build steps, external contracts, and decisions that cannot be inferred from the code. People and coding agents use the same documentation.

Visual quality matters. The target for interior controls is a very modern Windows style: flat, Fluent-like surfaces, clean typography, subtle hover and pressed states, and cohesive custom controls. Liquid Glass translucency, subtle gloss highlights, and glass-style gradients are allowed on new or changed controls. Native Windows title bars are the default; Mac-style window controls are an optional saved preference.

## Working principles

These principles bias toward caution over speed. For trivial tasks, use judgment.

**Think before coding.**
- State assumptions explicitly. If something is unclear or several interpretations exist, name them and ask instead of choosing silently.
- If a simpler approach exists, say so and push back when warranted.

**Simplicity first.**
- Write the minimum code that solves the problem: no unrequested features, no abstractions for single-use code, no configurability that was not asked for, no handling of impossible scenarios.
- If a change could be much shorter, rewrite it.

**Surgical changes.**
- Every changed line must trace to the user's request. Do not "improve" adjacent code, comments, or formatting, and match the existing style.
- Remove only the imports, variables, and functions that your own change made unused. Mention unrelated dead code instead of deleting it.

**Goal-driven execution.**
- Turn the task into a verifiable goal: a bug fix starts with a test that reproduces it; a refactor keeps tests passing before and after.
- For multi-step work, state a brief plan with a check per step (`1. [Step] → verify: [check]`), then loop until the checks pass.

## 1. Product and upstream relationship

- CompositorWindows is an independently maintained, native Windows 11 x64 port of Robbie Tilton's Compositor. Preserve the original attribution, MIT notices, and applicable third-party licenses. Do not imply that the Mac maintainer endorses the port.
- The aim is to follow the original editor's core compositing workflows, editing behavior, design, and `.comp` project format while using appropriate Windows implementations. Windows-specific refinements are welcome when they fit that foundation.
- The documented upstream baseline is Mac Compositor 1.0.4 at `a19db9011282399785dc18efcfded904627bdcc2`. Check `dependencies.lock.json`, `PROGRESS.md`, and current code before relying on that pin. Newer Mac functionality and full Mac parity are not established by the baseline.
- Treat upstream behavior as a product reference, not Swift/AppKit code to translate mechanically. Compare the observable behavior, data contract, and edge cases before designing a C++ implementation.
- A Mac PR's proposed branch is not necessarily its final behavior. For upstream-porting work, inspect the final upstream `main` implementation and any maintainer follow-up. A closed PR can have selected changes incorporated separately.
- Do not import a Mac-only product decision as a permanent restriction on this Windows project. Check the current Windows behavior, the user's request, and applicable maintainer decisions.
- Prefer a concrete compositing or photo-editing workflow over a parallel control or subsystem that duplicates existing behavior.

## 2. Architecture and implementation

The project uses C++20, Qt Widgets, and Direct3D 11. `docs/architecture.md` identifies the main entry points:

| Concern | Primary area |
| --- | --- |
| Document state and history | `src/core` |
| Editing and pixel operations | `src/editing`, `src/graphics`, `src/effects` |
| Rendering | `src/render` |
| Windows interface | `src/ui` |
| Project persistence | `src/persistence` |
| Codecs and foreground removal | `src/imaging` |
| Build and test targets | `CMakeLists.txt` |

- Locate the existing owner of state and behavior before editing: document model, undo command, renderer, preview, import/export path, persistence, UI, or test.
- Keep the document and history independent of window and graphics-device ownership. Rendering consumes document state; recreating a graphics device must not change the project.
- Reuse existing editing, adjustment, effects, and rendering paths instead of adding duplicate state or feature-specific lifecycles.
- Use C++ ownership and lifetime rules deliberately. Prefer RAII for Windows handles, COM objects, Qt objects, graphics resources, and temporary files. Check thread affinity and cancellation when work crosses the Qt UI thread or a worker.
- Validate sizes, indices, arithmetic, paths, encoded data, and external inputs before allocation or decoding. Report malformed or oversized input explicitly rather than returning a plausible but incomplete image.
- Keep dependency inputs pinned and maintain `dependencies.lock.json` accurately when an upstream or dependency baseline changes. Preserve provenance for shared upstream C code and third-party components.
- Avoid speculative refactors, duplicate verification frameworks, and work unrelated to the user's request.
- Do not write comments in code (C++, HLSL, CMake or tests): no line comments, block comments or trailing comments. The code is written and read by coding agents, so names, structure and tests carry the intent. Do not delete existing comments unless the change touches them.

## 3. Editing behavior and UI

- Preserve the existing layer model when changing move, transform, mask, clipping, group, adjustment, effect, crop, merge, import, or export behavior. Trace the affected preview, undo/redo, save/reopen, and flattened output paths.
- Ordinary layer transforms should retain source pixels unless the user explicitly applies a destructive operation. An applied destructive edit must leave metadata consistent with the resulting pixels.
- Preserve layer identity, order, visibility, opacity, blending, masks, transforms, editable metadata, and transparency when an operation is intended to retain them. Test transitions that intentionally discard editability.
- A temporary preview must have clear Apply and Cancel behavior. Cancel restores the prior document; Apply creates an appropriate undoable edit. Guard against a late worker result changing a cancelled or different document.
- Keep controls coherent with a very modern Windows style. Use the original Mac design only for layout and clarity, and retain native Windows title bars by default and the saved optional Mac-style appearance. Liquid Glass translucency, subtle gloss highlights, and glass-style gradients are allowed on new or changed controls.
- Application blue: `compositor::ui::accentBlue` in `src/ui/AccentColor.h` (`#067dff`, the Layers-panel opacity slider blue) is the only definition. Reach it as `layer_panel::accent` from `src/ui/LayerPanelTokens.h`, which also holds the shared control colors (`control`, `field`, `primary`, `disabled`, `separator` and the disabled variants) and sizes (`controlHeight`, `fieldRadius`, `numberFieldWidth`). Use these tokens for any selected, checked, focused or primary state; do not write a new hex blue or gray in a widget or style sheet.
- Options bars (Marquee, Lasso, Magic Wand, Crop and the next ones) are built from the shared controls, not from stock Qt widgets. Segmented choices use `SegmentedControl` (`src/ui/SegmentedControl.*`: a capsule with an accent pill that slides to the chosen segment; a refresh that re-applies the current choice must not cut the slide short). Other controls come from `src/ui/ToolbarControls.*`: `addToolbarTitle` and `addToolbarCaption` for the tool name and quiet labels, `markPillButton` for capsule buttons (a `QPushButton` takes `pill=true`, plus `primary=true` for the accent fill), `addNumberField` for a right-aligned number field without spin arrows and with its unit (such as "px") as an outside label, `addDropdown` for the capsule dropdown shared with the Layers blend selector, `addOptionCheck` for a check box (every `QCheckBox` in the application, in bars, dialogs and panels, is drawn by `StudioStyle` through `paintCheckBoxIndicator`: a rounded box filled with the accent blue and a white tick; never paint or style a check box indicator in a widget or style sheet; the one exception is the aspect-ratio lock `LinkToggle`, a chain button that stays a `QCheckBox` for its saved state and accessibility), `ColorWell` for a color button, and `OptionSlider` (`LayerPanelWidgets.h`) for sliders. Their style sheet is `optionsBarStyleSheet()` and is the single place to change how they look. Hide a bar widget through `setToolbarControlVisible`, never with `setVisible` alone. Tools that share a bar (the selection tools) show only their own controls.
- A color button in a menu, options bar, or dialog opens the same Windows color dialog as **Stroke Color** and **Background Color** in `src/ui/DrawingActions.cpp`: `QColorDialog::getColor` with the current color and a parent, and without dialog options. That preserves basic colors, Pick Screen Color, custom colors, and Add to Custom Colors, including colors already stored by those buttons. The Foreground and Background swatches keep the palette picker. A button that needs the canvas to follow the choice, such as the Gradient Map and Vignette colors, shows an instance of that dialog, still without options, as `chooseColor` in `src/ui/AdjustmentDialog.cpp` does; Cancel restores the stored color. The application style themes both color windows once, in `styleColorWindow` (`src/ui/VisualStyle.cpp`): capsule buttons, a blue OK, compact number fields and draggable value names. Do not restyle a color window at a call site.
- Use Windows shortcut labels and actual Windows interactions in UI documentation. Do not copy Command-key, Finder, AppKit, or macOS title-bar instructions into the Windows guide.
- For UI work, inspect the rendered application when feasible. Include a real screenshot or recording with the PR only when the visual change is substantial; a minor one, such as controls greying out, needs none. An offscreen Qt test alone does not establish the appearance or behavior of a native window.
- Check canvas display, export, thumbnails, and reopened projects for agreement when changing shared rendering behavior. Test device or software fallback paths when they are affected.

## 4. `.comp` projects and external files

- `.comp` is the editable project directory; it contains a manifest and image assets. PNG and JPEG exports are flattened derivatives and do not save editable project changes.
- The documented Windows reader accepts project versions 1–13 and writes the lowest version that can represent the document. Read `docs/project-format-v7.md` and `src/persistence` before changing a persisted field. Never substitute a newer Mac format version for the Windows version without implementing and testing the migration.
- Preserve supported older-project reads. Distinguish optional legacy fields from malformed missing required fields, and enforce version gates where the format requires them.
- Validate IDs, hierarchy, references, asset paths, regular-file requirements, dimensions, image budgets, and decoded data before installing a project into the live document.
- Keep the live document and existing destination recoverable on a failed load or save. Inspect the Windows storage implementation and test its actual interruption behavior; do not claim macOS-style atomic directory replacement without evidence.
- For a schema change, update the external format guide, compatibility handling, and meaningful round-trip and rejection tests. Exercise edit → save → reopen → render/export rather than checking only in-memory assignments.
- Mac-generated fixture exchange and full reciprocal compatibility remain unverified unless an actual comparison has been performed. `reference/README.md` describes the optional Mac capture and comparison workflow. A prepared fixture generator is not a completed Mac test.
- Import only formats and editable elements supported by the current Windows code. Describe conversions, omissions, or rejections honestly. Do not promise PSD import/export or preservation of Mac-only fields based solely on upstream support.
- Check real external files as well as synthetic fixtures when a change concerns an importer or codec. Keep parser provenance and license compatibility clear.

## 5. Limits, performance, and security

- Find the current enforcement sites before changing or quoting a dimension or memory limit. The project-format guide documents v7 storage limits; the Windows user guide separately documents a 100-million-pixel export ceiling. Editing, storage, rendering, and export can have different constraints.
- A new limit must address a demonstrated failure and must not reject valid work without justification. Record the input, dimensions, observed failure, and regression test.
- Bound allocation and decoding work for untrusted local projects and images. Treat Windows reparse points, path traversal, symlinks, partial packages, and replacement of destination files as part of file-safety review.
- Watch for excessive copies, repeated full-canvas work, blocking UI-thread tasks, resource leaks, and Direct3D/Qt lifetime problems. Measure performance claims with representative documents and hardware.
- Distinguish a local robustness issue from a network security claim. Do not present a speculative risk as an observed vulnerability.
- Never commit credentials, development signing keys, private user projects, raw verification dumps, or generated local logs.

## 6. Build and verification

- Use the repository's documented Windows toolchain and existing CMake presets. `docs/source-package.md` explains bootstrap, deployment assets, builds, and tests.
- A typical Release build and affected-test run is:

  ```powershell
  cmake --preset windows-x64-release
  cmake --build --preset windows-x64-release --target Compositor --parallel 4
  cmake --build --preset windows-x64-release --parallel 4
  ctest --preset windows-x64-release -R <affected-pattern> --output-on-failure
  ```

- Choose checks relevant to the change. Use the normal CTest suite, Qt tests, native interaction checks, or the ASAN preset when they address a concrete risk. Do not add a new test framework for a one-off change.
- Test changes to pixel kernels with irregular transparent edges, comparing interior pixels with an opaque equivalent, and with saturated colors beside black and white when color changes.
- Classify a failing test before changing code or expectations: determine whether production regressed, the expected behavior changed, the fixture is stale, or the environment is missing an input.
- `KNOWN-ISSUES.md` records existing full-suite discrepancies and an intermittent ASAN shutdown issue. A new run must report its own results; historical failures are neither automatic exemptions for new regressions nor passing tests.
- Some optional tests require external corpora or Mac reference fixtures. Mark those checks unrun or blocked when the inputs are absent. Never report prepared tooling, compilation, a static inspection, and observed runtime behavior as equivalent evidence.
- For an interactive or hardware-dependent change, record the actual Windows version, architecture, GPU or display configuration when relevant, test commands, inputs, results, and unverified paths. A fresh Windows machine or Mac fixture is not a prerequisite for every preview change.
- Test through production paths. A persistence regression should save and reopen a project; a preview regression should exercise Apply, Cancel, undo, and late-result behavior.
- When a paste or drag-and-drop passes its tests but fails in the application, first record the formats the application actually receives. Cover a file copied in the file explorer, an image copied from a browser, and a bitmap image.
- When a change creates or composes layers, also check a large image zoomed out with at least two layers of equal geometry. In tests, also compose at a reduced scale (for example 7 document units per pixel), not only at 100%.

## 7. Documentation and pull requests

- Make one coherent, independently reviewable change. Keep unrelated defaults, refactors, dependency upgrades, and ported features separate unless they are required for the same behavior.
- Keep coordination to these four files: `AGENTS.md`, `PROGRESS.md`, `VALIDATION.md`, and `KNOWN-ISSUES.md`. Update them in place only when their actual status changes. Do not create handoff reports, agent diaries, task ledgers, completion matrices, or duplicate descriptions of the implementation.
- Documentation should explain user workflows, build steps, external contracts, and decisions that are not evident from code. Update the relevant guide when a user workflow or file contract changes.
- Keep generated logs, test results, screenshots used only for verification, and local experiments out of Git. A deliberate product screenshot or a real test fixture is different: give it a purpose and provenance.
- In a PR, explain the user problem, the implemented behavior, intentional differences from upstream, affected compatibility, and the checks actually run. Include a screenshot or recording for substantial UI changes (see section 3) and reproduction steps for bug fixes.
- For upstream synchronization, identify the upstream commits considered and classify each as ported, already covered, Mac-only, or blocked. Do not advance the upstream pin or claim release parity merely because some commits were ported.
- Do not commit `PR_REVIEW_*.md` files or other local review artifacts unless the user explicitly asks for them to be tracked.
- The published preview is unsigned and updated manually. Do not describe a local build as a signed or fully reproduced release. Packaging and distribution claims require their own checks.
- Do not publish social announcements or propose announcement angles unless asked. Do not use "community" as project branding. Preserve historical commits and compatibility identifiers; do not rewrite history to alter old wording.

Choose work that addresses the user's current request. Avoid speculative refactors, new verification frameworks, and repeated checks without a new change or failure. Use the existing CMake/CTest targets and checks appropriate to the change. Preserve known failures accurately; a deferred comparison is not a pass. Fresh Windows hardware and Mac fixtures are not prerequisites for this preview's publication.

## Before finishing

Verify that the change serves the requested workflow, uses the existing owner of state, preserves editable data where intended, and has a coherent preview/undo/save lifecycle. Confirm the actual Windows behavior and tests, document any remaining limitation, and make no unsupported Mac-parity or release claim.
