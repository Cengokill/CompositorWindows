# Compositor Windows 1.6.13

## New features

- **File → Export Image** can now write a layered **PSD** with a flattened copy inside, keeping layers, folders, opacity, visibility, blend modes and, where a PSD can hold them, masks and clipping. Each layer is saved as the pixels it shows inside the canvas, so text, shapes, effects and transforms stop being editable there, and adjustment layers are only part of the flattened copy. Projects with 16-bit or HDR layers give a 16-bit file, with values above white clipped. The **Changes** row lists the text, shape, effect, adjustment and clipped layers affected.
- **Copy** and **Paste** now work on whole layers and folders, with their masks, effects and editable text and shapes, when there is no pixel selection and no mask is being edited, within a project or between tabs. **Paste** centres the copies on a canvas that already holds pixels; **Edit → Clipboard → Paste in Place** (**Ctrl+Shift+V**) keeps their positions. Other applications, or another Compositor window, get one merged image limited to the canvas. A clipped layer copied without its base has the clipping drawn into its pixels. The **New canvas** card of a new tab starts at the size of the copied layers, as it does for a copied image.
- With the **Move** tool, **Alt+Arrow** duplicates the selected layers and folders and moves the copies by 1 px (**Alt+Shift+Arrow**: 10 px), from the canvas or the Layers panel. Holding the key makes a copy at each repeat. Nothing happens if the selection has no visible image layer.

## Improvements

- **Smear** tool strokes (**Liquify**, **Blur** and **Smudge**) are much smoother.
- New shapes and text, and **Layer via Copy** of a selection, now go to the top of a selected folder, like a new blank layer. With a layer selected, new text goes just above it instead of at the top of the document, joining its clipping stack when added inside one.
- Without a pixel selection, **Layer via Copy** (**Ctrl+J**) now duplicates all selected layers and folders in place, without touching the clipboard.
- For a project opened from a `.psd` file without artboards and not yet saved, **Export Image** now starts on **PSD** under that file's name, until you export it in another format. Saving under that name replaces your original, after Windows asks you to confirm: editable text and shapes, pixels outside the canvas and anything Compositor could not import are lost, and a CMYK file becomes RGB.

## Fixes

- The **Fill** well of the Shape bar now shows the color of your next shape, not that of the selected one: the foreground color, or the last color confirmed in **Fill** until the foreground color changes. **Update Shape Style** applies that color, and recoloring a selected shape no longer changes the background color.
- **Done** and **Cancel** in the Type bar, **Apply** and **Cancel** in the Gradient bar, and **Update Shape Style** are no longer greyed out.
- A shape you are drawing now shows, with its stroke, at its place in the layer stack instead of on top of everything.
- A single shape dragged with the **Move** tool now keeps up with the pointer, and so does a single layer under a shape. Folders, adjustment layers, effects, blend modes or clipping, on the dragged layer or above it, can still cause a lag.
- Layers hidden by their clipping base are now ignored like other hidden layers by **Auto Select**, snapping, **Distances**, **Align**, **Distribute** and when moving a folder or several layers.
- **Clone Stamp**, **Spot Healing** and **Smear** now prepare the graphics processor as soon as you pick them, so a first stroke no longer runs on the processor just because Brush and Eraser were never used.
- Importing a Photoshop file without artboards now puts layers in the right folders and keeps folder masks and clipping masks between layers. A layer clipped to a layer without pixels comes in hidden, without a message, and clipping that involves a folder comes in unclipped. Pass-through folders no longer raise a blend mode warning.
- Unlinked layer masks in Photoshop files now stay unlinked.
- 16-bit PSD and PSB files no longer import too bright.


# Compositor Windows 1.6.7

## New features

- **Help → MCP Control** lets a local MCP client, such as an AI assistant, inspect and edit your open projects through `CompositorMcp.exe`. It is off until you allow it. An allowed client can also open files and close projects, so use only clients you trust.
- A new **Anti-alias** box in the Brush and Eraser bar: clear it to paint and erase hard, pixel-sharp edges like a pencil. Hardness is disabled while it is clear.

## Improvements

- Rotate by dragging just outside any corner of the transform frame, with a curved arrow and the angle beside the pointer. It replaces the handle above the frame, so a drag there now rotates instead of moving or selecting a layer.
- The **New canvas** card starts at the size of the last blank canvas you created with it, also after restarting. A copied image still sets the size of a new tab.
- New blank layers, pasted images, shapes and **Layer via Copy** of a selection join a clipping stack when added inside it.
- **Paste** with a folder selected now puts the layer above the folder instead of inside it.

## Fixes

- Brush and Eraser strokes now show while you drag, and fast strokes follow the mouse path much more closely.
- Hiding a clipping base now hides the layers clipped to it, on the canvas and in image exports, and dims their rows in Layers. **Trim** ignores them, as well as layers in hidden folders. Merging them leaves them out of the result, like other hidden layers.
- Duplicating a clipping base with **Duplicate Layer**, Alt-drag with the Move tool, or **Layer via Copy** without a selection no longer splits its stack: the copy goes above it.
- In the Layers panel, Alt-drag now duplicates from a layer's thumbnail or name, including the bottom of the row, and releasing Alt before the mouse button keeps the copy.


# Compositor Windows 1.6.6

## New features

- For a document opened from an image and not yet saved as a project, **Export Image** now starts with that image's name, folder and format (PNG, JPEG, TIFF, OpenEXR or GIF), and **Save Project** offers a `.comp` project of the same name beside it, such as **photo 2.comp** when **photo.comp** is already there. Once the project is saved, **Export Image** uses the project name. Exporting under the suggested name in the same format replaces the original file, after Windows asks you to confirm.

## Improvements

- **Export Image** now opens on the format you last exported, also after restarting, when the document offers that format. A format already exported from the document comes first, then, until the project is saved, the format of the image it was opened from. **Channel Pack** is preselected only for the document that used it.

## Fixes

- Importing or dropping a Photoshop file together with images or PDFs when the welcome tab is the only one no longer loses those images and PDFs: they open in a tab of their own, beside the Photoshop file.

# Compositor Windows 1.6.5

## New features

- Click **Current** in the Compositor color picker to go back to the color it opened with, without closing it. **New**, above it, shows the color you are choosing. For text you are editing, **Current** gives each character its own color back.

## Improvements

- The color picker is easier to read: a rounded color field whose marker is filled with the chosen color, a slimmer hue strip with a pointer on each side, and the sampling hint, **OK** and **Cancel** along the bottom.
- The layer effect windows (Stroke, Drop Shadow, Color Overlay, Inner Shadow, Outer Glow and Inner Glow) use the application's style, with units on sizes, distances and angles. Drag a value's name to change it.

## Fixes

- A layer's **Stroke** effect is the same thickness in every direction, and sizes above 24 px are now drawn at their full size. **Inside** draws inside the edge and **Center** spreads to both sides. The edge is where the layer is at least half opaque, so existing strokes can look different: on partly transparent pixels the stroke color can show through, and pixels less than half opaque get no outside stroke.
- Brush painting far past a layer scaled down to 75% or less in both directions no longer stops with a budget error when the stroke fits at the displayed size. The layer switches to the resolution it is displayed at, so finer source detail is lost, the status bar says so, and Undo restores the original. Painting on a mask, on animated, 16-bit or HDR layers, and the Clone, Heal and Retouch tools are unchanged.
- Closing **Text Color** with **OK** or **Cancel** no longer removes what you typed while it was open.
- Selected text stays visible on black and dark backgrounds: the highlight now inverts the pixels under it, letters included, instead of drawing a black block. On mid gray it stays faint.

# Compositor Windows 1.6.4

## New features

- See how much a selection is feathered: the status bar shows its total next to its size, such as **Selection 120 × 80 px · Feather 6 px**. A hard edge, or an outline still being drawn, shows no feather.
- Drag a corner handle of a text you are editing to scale the text itself (size, tracking and leading), with the opposite corner held in place. The side handles still resize the text frame.
- A new text, from a click or a dragged frame with the Type tool, starts with "Lorem Ipsum" selected: type to replace it. Done or a click elsewhere keeps it as a text layer; Escape or Cancel discards it.

## Improvements

- **Expand**, **Contract** and **Feather** in the selection options bar share one pixel amount, 5 px by default and up to 500, remembered for each open project. **Select > Expand…**, **Contract…** and **Feather…** start from it and update it.
- Repeated Feathers now stop at 250 px in total. At that limit Feather does nothing and adds no Undo step. Moving the selection or its pixels, flipping or rotating the canvas keeps the total.
- While you edit text, selected text is white on a black highlight, the caret blinks at the Windows rate and hides while text is selected, and the pointer is an I-beam except over the frame handles.
- Double-clicking a text with the Move tool opens it for editing much faster in a large document. Options bars now share one height, so switching tools no longer resizes the canvas when the options fit on one row.
- The size label beside the pointer shows the width and height on two lines, and it also appears while you resize a text frame.
- The Foreground and Background swatches and the color buttons of the Brush, Type and Shape options bars and of the Canvas Size, Export Image, Vignette and Gradient Map windows share one look: a rounded square with a thin light outline, so black stays visible, and a blue outline when focused. The color buttons are smaller and square.
- In the tool rail the Background swatch leaves a gap around the Foreground swatch, and the **Default colors** and **Swap** buttons sit beneath them with larger click areas and new icons.

## Fixes

- Expand and Contract keep a selection's corners sharp, and a rectangle's square, instead of rounding them.
- A text from a Photoshop file with a forced line break (Shift+Enter) keeps its lines when you edit it, instead of joining them and widening the frame.
- A click with the Move tool that does not move the pointer no longer shifts the layer by snapping.

# Compositor Windows 1.6.3

## New features

- See pixel distances while you move layers. Turn on **View > Distances**, then drag with the Move tool: each side shows the gap to the nearest visible layer level with it, or to the canvas edge. With the Move tool between drags, hold Ctrl and point at another layer to measure to it, or outside any layer to measure to the canvas edges.
- See the size of what you draw next to the pointer. A label shows the width and height while you drag out a Marquee, or a rectangle or ellipse with the Shape tool, or resize layers with the Move tool, and the length of a line. Shapes and lines also show it in the status bar.

## Improvements

- The installer's license page shows the CompositorWindows repository address.

## Fixes

- On a text layer you edit again, pointing at a font in the font list (or moving through it with the arrow keys) or at a style in the Style menu now previews it on the canvas. Before, only the frame moved and the text changed after you chose.

# Compositor Windows 1.6.2

## New features

- Add beams of light and haze that follow the depth of a photo with **Filters > Volumetric Light**. Click or drag on the canvas to move the light. **Extract Depth** adds the depth map as a new layer.
- Smooth grain and colored speckle with **Filters > Reduce Noise**, or keep it editable with **Image > Adjustments > New Adjustment Layer > Reduce Noise…**, which is computed in the background. Projects with this layer use format version 24, which earlier versions cannot open.
- Convert the selected layers between 8 and 16 bits with **Convert to 16-Bit** and **Convert to 8-Bit** in the Layer menu and the Layers context menu.
- Hide the selection outline, guides and layout grid with **View > Show Extras** (Ctrl+H) to see the picture alone.
- See the selection size in the status bar while you draw a Marquee and after you select.
- Hold Space while drawing a rectangle or ellipse Marquee to move it.
- Press Enter on the New canvas card to create the canvas, or Ctrl+V to create one from a copied image.
- Double-click the name of a value in options bars, adjustment and filter windows to restore its original value.

## Improvements

- Motion Blur and Gaussian Blur apply much faster at large distances and radii. Large blurs on 8-bit layers use the GPU when one is available.
- **Select > Feather** is much faster with large radii.
- Adjustment, filter and selection panels open where the last one was left, starting centered on the canvas's right edge.
- Adjustments, filters, color windows, Camera Raw, Export Image, Remove Background, Unsaved Changes, Canvas Size and Image Size use the new style. In adjustment, filter, color, Canvas Size and Image Size windows, drag a value's name to change it.
- Gradient Map and Vignette colors open the Windows color window, with a live preview.
- Layer rows light up in Liquid Glass under the pointer, and tooltips use Liquid Glass.
- **File > Open Recent** shows the folder of each project.
- Set the Feather Selection radius on one line and drag its name to change it.
- Adjustment layer panels no longer show Preview: the canvas always shows the layer. Levels' Reset is on the Channel row.
- Camera Raw's Luminance noise reduction keeps edges sharper, but takes longer on large photos.
- Rulers use the application's grays. Long status bar hints end with … and show in full in a tooltip.

## Fixes

- Undo stops at a newly created canvas instead of returning to the start page.
- On French and Belgian AZERTY keyboards, Ctrl+; and Ctrl+, move layers up and down, and the , and ; keys resize the brush.
- Brush size keys work again after you click a layer in the Layers panel.
- Gaussian Blur and Motion Blur adjustment layers no longer show tiles when zoomed out, and match the export more closely between 100% and 200%.
- The Motion Blur filter no longer cuts its trail short on layers away from the canvas edges.
- A large image placed over a layer of the same size stays visible when zoomed out.
- Guides hidden with **View > Guides** or Show Extras no longer snap.
- The Layers panel greys out Blend and Opacity during a brush or eraser stroke again.
- The Layers panel's adjustment and filter layer buttons are unavailable when nothing in their menus is.
- The Last Filter progress window shows its progress and Cancel instead of opening empty.
- The clear button is centered in search fields, and Search fonts matches the other search fields.

# Compositor Windows 1.6.1

## New features

- Export layers as PNGs trimmed to their visible pixels. Right-click a layer and choose **Export Layer as PNG…**, or select several layers and choose **Export Layers as PNGs…** to save one file per layer in a folder.
- Hide, show and clip every selected layer at once. **Hide Layers**, **Show Layers** and **Create Clipping Mask** (Ctrl+Alt+G) apply to the whole selection and undo in one step.
- Set layer opacity with the number keys while Marquee, Lasso, Polygon or Magic Wand is active, as you already could with Move.

## Improvements

- The menu bar menus, Command Palette, Keyboard Shortcuts, Check for Updates and About Compositor use Liquid Glass. Over bright images the glass darkens to keep text readable.
- Follow a layer export as each file fills a glass tile and gets a check mark. Large batches show a progress bar, and Cancel reports how many files were written.

## Fixes

- Opacity number keys work with the top row of AZERTY keyboards and with the numeric keypad, and still work after you click a layer in the Layers panel.
- The export progress window shows its text and progress instead of opening empty.

# Compositor Windows 1.6.0

## New features

- Work in a refreshed interface. Tool options bars, the Layers panel, project tabs, the New canvas card and the status bar share a new look and one accent blue.
- Choose from Liquid Glass drop-down lists in the tool options bars, the Layers panel's Blend control, filter panels, Camera Raw and New canvas. The Layers panel's adjustment, filter and effect menus and this What's New window use the same glass.
- See redesigned check boxes across the application. Tool options bars add new sliders, segmented choices and capsule buttons.
- Hold the Marquee, Lasso, Wand, Brush or Shape button to pick another variant. Drag a number field's caption in the tool options bar to change its value.
- See where layers will land as you drag them in the redesigned Layers panel. Drop between rows to reorder, or onto a folder to move layers inside.
- Feather a selection directly from the tool options bar. Lasso, Magic Wand, Crop and Brush now group their settings by tool.
- Choose Standard, Optimized or Progressive JPEG. Export an interlaced PNG, keep transparency or fill transparent areas with a background color.

## Improvements

- Zoom through deep layer stacks more smoothly with Alt+wheel, including documents with masks, folders and adjustment layers.
- Start Blur strokes faster on 8-bit layers. Smudge and Liquify respond sooner as you drag, and Texture previews update faster in Camera Raw.
- Install with the new setup EXE bearing the Compositor icon. The x64 MSI and portable ZIP are also available.

## Fixes

- The Layers panel shows the current editing target when you select a layer with a mask. Use the selector to switch between the image and its mask.
- Center a layer using the canvas guides. A hidden layout grid no longer pulls the layer off center.
- Preview, apply and export Lens Effects on larger SDR images, including 2240 × 3360 photos. Full-resolution SDR rendering supports up to 8 million pixels.

# Compositor Windows 1.5.13

## New features

- **Faster zoom.** Zoom more responsively with Alt+wheel, while the last rendered view stays visible until the new view is ready.
- **Faster layer visibility.** Toggle layers more responsively, including in multi-layer documents.
- Select a layer on the canvas with Move to reveal its row in Layers and expand its parent folders. An active search can still hide the row.
- Change a selected shape's fill with Background Color when the Shape tool is active. The options bar shows controls relevant to the selected shape.
- Reopen these notes from **Help > What's New**.

## Fixes

- Auto-select chooses the visible layer under the pointer even inside the current layer's transform bounds.
- The Hand tool shows an open hand at rest and a closed hand while dragging.
- Reading notes in a development build no longer marks the stable package's notes as read.

# Compositor Windows 1.5.12

## New features

- Add up to three colored directional lights and a shared glow around a detected subject with **Filters > Rim Light**.
- Sharpen images with a pixel filter or an editable adjustment layer. Adjustment layers use Windows project format v23.
- Align and distribute selected layers from the Layer menu or Move toolbar.
- Set custom crop ratios and snap crop bounds to document edges.

## Improvements

Automatic update checks run at startup as well as periodically when enabled. Crop previews are more responsive.

## Fixes

What's New appears on first launch. Clicking a layer name selects it without changing visibility.

# Compositor Windows 1.5.9

## New features

Add editable Vignette, Tonal Contrast and Lens Effects adjustment layers. Their settings, masks, opacity and history stay in the layer stack without changing the source pixels. Projects use Windows format v20 for Vignette, v21 for Tonal Contrast and v22 for Lens Effects.

## Improvements

The application icon uses the updated Compositor artwork. Lens Effects previews retain fine image detail while editing.

## Fixes

Changed Brush and Erase strokes now create their own undo step, including when an opacity or shape-style edit is open. Escape during a stroke leaves that other edit in place; mask painting follows the same history behavior.

# Compositor Windows 1.5.8

## New features

- Add Anamorphic Flare, Starburst, Mist, Prism or Bokeh with **Filters > Lens Effects**. Preview the result, apply it to the pixel layer and undo it in one step.
- Read **What's New**, with release notes embedded for offline use.

## Release details

Lens Effects uses a reduced preview and renders the full layer on Apply. Large images can be slow or exceed the filter memory budget. Editable Lens Effects layers and pixel parity with the Mac renderer are not included. The project format is unchanged.

See the [release notes on GitHub](https://github.com/Cengokill/CompositorWindows/releases/tag/v1.5.8) for screenshots and pull requests.

# Compositor Windows 1.5.6

## New features

Animated GIF layers, Photoshop artboards in separate documents, Channel Pack PNG export and multipage PDF import are new in this release.

## Improvements

Pen pressure controls, searchable layers and fonts, editable line styles, smooth rectangle corners and a responsive toolbar are new in this release. The About dialog displays the release version.

## Fixes

Live brush and Clone Stamp previews retain painted pixels outside the original layer bounds.

## Release details

See the [release notes on GitHub](https://github.com/Cengokill/CompositorWindows/releases/tag/v1.5.6) for details and screenshots.

# Compositor Windows 1.2.0

- **File → Focus Stack Images** combines 2 to 16 photos of the same size into a layer or a new document.
- **RAW Development → Camera Raw…** imports a 16-bit sRGB layer and opens Camera Raw Filter. The filter adds adaptive Shadows and uses the layer's native resolution for previews when memory allows.
- **16-bit editing** keeps the original precision through most pixel edits, filters and adjustments. Tools that need 8-bit pixels ask before converting the layer.
- **HDR and OpenEXR** keep highlights above white through supported edits, project saves and OpenEXR export. The canvas displays an SDR preview. **Layer → Convert HDR to 16-Bit…** enables tools that need integer pixels.
- **CMYK profiles** support ICC-based import, on-canvas proofing and CMYK JPEG, TIFF and PDF export. The working pixels are RGB. A saved CMYK profile requires project format v15 or later.
- **Progressive Blur and RGB Split** are available as filters. Both are also available as editable adjustment layers, alongside Bloom / Glow. These layers use project format v16.
- **Long Windows paths** are supported when saving projects, with recovery of the previous project if the save is interrupted.

See the [user guide](user-guide.md) for workflows and format limits.

# Compositor Windows 1.1.0

Version 1.1.0 is the first build that reports its release number: the executable, the update check, and the packages all read it from `project(VERSION)` in `CMakeLists.txt`. Packages use the stable channel instead of the community preview. Compositor checks GitHub for new stable releases and links to their page; installing an update is still manual.

This release adds the keyboard shortcut editor (Help > Keyboard Shortcuts), File > Open Recent, the daily stable release check, new canvas presets with print units and backgrounds, the layout grid and snap targets, editable Photoshop shapes, RAW development before import, canvas-only full screen (F11), 90° canvas rotation, one-page PDF export, Color Balance and Black & White controls, restyled Camera Raw sliders with double-click reset, background project saving, and cropping of oversized PSD layers.

# Compositor Windows preview 0.1.8

This independent Windows 11 x64 port is based on Compositor 1.0.4 at
`a19db9011282399785dc18efcfded904627bdcc2`. Compositor was created by
[Robbie Tilton](https://github.com/robbietilton/Compositor); the original MIT
copyright and dependency notices accompany this distribution. This independent
port does not imply upstream endorsement.

Version 0.1.3 defaults to the native Windows title bar and system controls.
**View > Appearance > Mac-style title bar** enables the optional colored controls
on the left. Switching is immediate and the preference is saved. The rest of the
interface retains the design introduced in 0.1.2.

The 0.1.2 update applies a consistent dark visual design informed by rendered
Mac references: custom window controls, bundled Inter typography, rounded fields,
menus and tabs, compact adjustment panels, colored Hue/Saturation sliders and
a project picker. Layer rows place visibility, image and mask thumbnails before
the name. The vector tool rail and keyboard shortcuts remain available.

Version 0.1.5 adds canvas text editing and paragraph boxes, CPU layer effects, horizontal PSD and PSB type import, and the destructive Camera Raw Filter. Paragraph fields that need them are stored as project version 12. Camera Raw replaces the active image layer, docks to the document window, and is not saved in the `.comp` project. There is no camera profile or kelvin preset. Guided Upright is a two-line heuristic, its guide lines are not drawn, and geometry is a CPU homography. Full Mac equivalence is not claimed. Version 0.1.4 prepared the public repository and package naming; its editing behavior matched 0.1.3.

Version 0.1.6 keeps a partial text selection on the chosen glyphs and keeps the font and style chosen in the type menus. PSD and PSB import keeps Unicode layer names, and imports the merged composite when layer records cannot be decoded. An installed Photoshop PostScript font name is mapped to its DirectWrite family. While a Camera Raw slider is moving, the preview is limited to 1024 pixels on the long edge and then refines to 2048; OK still commits the full-resolution layer.

The same 0.1.6 preview opens welcome Import image, File > Import Image, the Export Image destination, and Save Project in Windows Explorer. An untitled import or save starts in Downloads. Save Project As starts in the current project folder when that folder exists. Import stays with the project that opened the picker. A second picker is refused, and the status bar reports that a file picker is already open. A JPEG name ending in .png is written as .jpg, and a PNG name ending in .jpg or .jpeg is written as .png, without appending the extension twice. Live text rows and the Type tool show an Aa glyph; the row subtitle is Text, and mask thumbnails stay in place. Filters > Last Filter (Ctrl+Alt+F) repeats the last Filters-menu apply with the same settings as one undo step. The menu item shows the remembered filter name. Image-menu adjustments and Content-Aware Fill are not remembered, and that choice is not stored in the `.comp` project. Filter Apply allows up to 4 GB of transient working memory, enough for a 100-megapixel apply, separate from the 1.2 GB import and merge caps. Color Overlay recolors a layer inside its existing alpha. Help → Command Palette… (Ctrl+Shift+P) lists currently bound commands and tools. Arrow keys move the highlight, and Enter runs the selected command.

Version 0.1.7 shows a navigator at the bottom-right of the canvas when zoom or pan leaves part of the document off-screen. It shows the whole composite and a rectangle for the visible area. Click or drag inside it to move the view. The picture updates shortly after editing pauses, and a brush or retouch stroke keeps the current picture until the stroke ends. The mouse wheel pans, including with Ctrl. Alt and rolling the wheel forward zooms in, and backward zooms out, around the pointer; one notch multiplies or divides the zoom by 1.25. Dragging a layer keeps that layer on screen while its preview finishes, and a later drag does not reuse the previous layer's preview. Auto-select layer starts checked. Camera Raw guided-upright lines stay visible on the preview, aligned with the image while zooming or panning, until Clear Guides, Cancel, or OK.

Version 0.1.8 shows horizontal and vertical rulers at the edges of the canvas. They display document pixels and stay aligned with the image at fit, at actual pixels, and after zooming or panning. View → Rulers (Ctrl+R) shows or hides them, and hiding them returns that margin to the canvas. Drag from the top ruler to add a horizontal guide, or from the left ruler to add a vertical guide. Drag a guide to move it; its position is shown while the pointer moves. Releasing the pointer commits one undo step. Escape cancels the drag. Releasing a new guide back on its ruler, or releasing a guide outside the document on its axis, cancels it and leaves the document unchanged. Opening a project shows the guides saved in it. View → Guides shows or hides guides and adds one at the vertical center when the document has none. View → Snap includes those guides while transforming.

The current source starts a new session with the rulers hidden. **File > Open Project** and the welcome **Open project** button use the Windows folder picker, start in Downloads, and accept one or more `.comp` folders. A 16-bit RGB PSD or PSB layer keeps its samples. Saving that document writes project format v13 and a 16-bit PNG. PNG export stays 16-bit for a visible root layer that is not clipped and has no adjustment or effect. A gradient, fill, invert, clear, brush, clone, blur, smudge, liquify, most filters, Camera Raw light/color/curves/geometry, and adjustments keep the extra precision. Spot Healing, Lens Correction, Content-Aware Fill, and some Camera Raw corrections ask to convert to 8-bit first. JPEG export is 8-bit. Transform fields show position, size, and angle without trailing zeros. **File > Export Image** also writes a one-page PDF at the document's print size, with a chosen scale and background in the preview; Cancel leaves an existing file unchanged.

## What you can do

Import PNG, JPEG, TIFF and HEIC images; arrange layers and masks; select,
transform, paint and adjust images; undo and redo; save layered `.comp`
projects; and export flattened PNG or JPEG images. Background removal runs
locally with the included model. No account or model download is needed at
first launch.

The MSI and portable ZIP contain the same application. Portable users open
`Compositor.exe`. Installation, user guide, dependency notices and corresponding
source accompany the package. The build is unsigned; Windows may display an
unknown-publisher warning. Do not disable Windows security to run it.

## Limits of this preview

- Large soft brushes can fall short of 60 updates per second. On a Core Ultra 9
  285K with RTX 5070, two native runs on 4000 × 4000 images with 800 px soft
  brushes measured dispatch p95 of 11.7–15.5 ms on hardware and 19.1–24.4 ms on
  software rendering. Event-to-display-flush p95 was 38.6–50.4 ms; stroke start
  and release reached 427 and 522 ms. Both runs passed 6/10 unchanged 16.7 ms
  dispatch gates. Background CPU load was present; these are neither controlled
  idle measurements nor physical input-to-screen latency measurements. This is
  an explicit preview performance exception.
- Background removal can retain background color around fur and fine strands.
  Transparent objects such as soap bubbles are a known failure. Advanced
  refinement can worsen an edge; inspect before applying and use mask painting
  for cleanup. No-subject detection is not reliable on every textured image.
- Full Mac equivalence, reciprocal project exchange, Photoshop compatibility,
  physical pen input and broad hardware/accessibility certification are
  unverified. Keep backups of complete `.comp` directories when exchanging files.
- Updates are manual. This build ignores development update feeds and does not
  provide an automatic update service. Install a newer MSI or extract a newer
  portable download separately.

Validation retains six source/reference-test discrepancies. The sanitizer build
also has an intermittent process-exit stall after successful test work, including
a captured ASAN allocator wait during CRT shutdown. Its cause remains unresolved.
The distributed executable uses the normal build, whose full regression completed.

Clean Windows installation has not been tested. The user accepts existing local
verification for this preview. Downloads are published in the GitHub releases for this repository.

## Demonstration

The separate demo ZIP contains redistributable inputs, **After the wind.comp**,
its PNG export, and the backdrop generator. The dandelion photograph is public
domain; credits and the editing exercise are in the demo's README.
