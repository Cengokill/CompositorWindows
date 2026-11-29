# Project format at a19db9011282399785dc18efcfded904627bdcc2

This reference describes the pinned upstream storage contract. macOS wire fixtures and exchange remain unverified; [reference/README.md](../reference/README.md) describes the capture harness. The Windows implementation is in [src/persistence](../src/persistence). The older upstream `docs/project-format.md` stops at v6 and incorrectly describes selection restoration. `EditorSession+Projects.swift:20–37` restores the active layer, resets history, fits the viewport, and starts with no document selection.

`.comp` is a directory containing `manifest.json` and `images/`. `ProjectStore.swift:10–42` defines the actual Codable records; saves default to **version 7**, and the reader accepts versions 1–7. Images are named `<UUID>.png`; masks are `<UUID>.mask.png`. The exact filename comparison uses Foundation's uppercase `UUID.uuidString`. JSON UUID values may be parsed case-insensitively, but asset names are checked against the normalized UUID string.

| Manifest key | Wire value and decoding |
|---|---|
| `format` | Required string `com.compositor.project` |
| `version` | Required integer 1–7; new snapshots use 7 |
| `colorSpace` | Required string `sRGB` |
| `resolution` | Optional finite number 1–9600; absent/null installs as 72 |
| `documentID` | Required UUID string |
| `width`, `height` | Required integers, each 1–30000 |
| `activeLayerID` | Optional UUID string; if present must identify a layer |
| `layers` | Required array, bottom-to-top sibling order; maximum 10000 |

| Layer key | Wire value and decoding |
|---|---|
| `id`, `name`, `isVisible`, `transform` | Required UUID, string, Boolean, object |
| `imageFile` | Optional exact UUID filename; nil permits blank layers |
| `parentID`, `isGroup` | Optional UUID/Boolean; no parent is root, nil group installs false |
| `opacity`, `blendMode` | Optional finite 0–1 number/raw enum string; install defaults 1/Normal |
| `maskFile`, `maskEnabled` | Optional exact mask filename/Boolean; mask enabled defaults true |
| `maskSourceID` | Optional UUID live-alpha dependency |
| `adjustment` | Optional `LayerAdjustment` object; v7 only |
| `maskPlacement` | Optional complete transform; requires a mask file |
| `maskLinked` | Optional Boolean; linked defaults true when a mask exists |
| `shape` | Optional `LayerShapeStyle`; becomes live only with a corresponding image |

The Swift types use synthesized Codable, without `init(from:)` or custom `CodingKeys`. A non-optional stored property with an initializer still requires its key during decoding; an initializer is **not** a missing-key fallback. Optional missing/null keys decode nil. Unknown keys are ignored by the upstream decoder. Optional nil values are omitted by the encoder. The Windows implementation must retain the distinction between valid legacy omission and malformed omission of required fields.

`LayerTransform.swift:18–30` requires `origin`, `size`, `rotation`, `flipX`, `flipY`, and `sampling`. The expected Foundation CGPoint/CGSize wire representation is `[x,y]` and `[width,height]`; the Mac harness records the actual runtime representation before declaring exchange verified. Origin, size and rotation must be finite; size is 1–300000 per side, absolute origin is at most 1000000, and rotation has no numeric limit beyond finiteness. Sampling strings are `Nearest`, `Smooth`, and `High quality`. Coordinates use a top-left document origin and clockwise rotation about the rectangle center. Typed fractions are retained.

The 13 blend strings are `Normal`, `Multiply`, `Screen`, `Overlay`, `Darken`, `Lighten`, `Difference`, `Color Dodge`, `Color Burn`, `Hue`, `Saturation`, `Color`, and `Luminosity` (`LayerAppearance.swift:4–8`). A folder requires full opacity and Normal. Before v3 only these defaults are valid, even when the keys are supplied.

Version gates are validated in `ProjectStore.swift:177–214`: v1 forbids parents and groups; v2 adds groups; v3 permits non-default appearance; v4 permits raster masks; v5 permits live-mask links; v6 permits folder masks; v7 permits adjustment layers. `maskPlacement`, `maskLinked`, `shape`, resolution, and newer optional adjustment settings have no additional explicit version gate in this pinned source. Do not infer gates solely from field chronology. `maskEnabled` requires `maskFile`; `maskPlacement` requires `maskFile` and a valid transform. `maskLinked` alone is accepted, although without a mask it has no installed effect.

Adjustments (`LayerAdjustment.swift:28–66`) require `kind`, `hue`, `saturation`, `lightness`, `colorize`, `levels`, and `curves`. Optional `hsvSettings` overrides the legacy HSV scalars; optional `exposureSettings`, `gradientMapSettings`, and `grainSettings` resolve to their defaults when absent. Kind strings are `Hue/Saturation`, `Levels`, `Curves`, `Exposure`, `Gradient Map`, and `Grain`. All parameter families are validated even when inactive. An adjustment cannot be a group or carry an image file; it can carry masks and can be a clipping target.

| Nested object | Required shape and validation |
|---|---|
| `HueSaturationSettings` | `range`, `colorize`, `invertRange`, `adjustments`, `bands`. Ranges: Master/Reds/Yellows/Greens/Cyans/Blues/Magentas. Enum-keyed Swift dictionaries encode as alternating key/value arrays, not JSON objects; actual Mac probes remain pending. Empty adjustments are valid. Each adjustment has `hue`, `saturation`, `lightness`; finite limits ±360, ±100, ±100. Bands have finite `falloffStart`, `rangeStart`, `rangeEnd`, `falloffEnd`; validator does not impose ordering/range limits. |
| `LevelsSettings` | `channel` (RGB/Red/Green/Blue), `ranges` array of exactly four objects. Each has black [0,254], white [black+1,255], gamma [0.1,9.99], outputBlack/outputWhite [0,255]. Validation requires equality to normalized values. Reversed output endpoints are valid. |
| `CurvesSettings` | `channel`, `channels` array of four arrays. Each has 2–32 `{x,y}` points, finite [0,255], first x=0, last x=255, strictly increasing x. |
| `ExposureSettings` | `exposure` [-20,20], `offset` [-0.5,0.5], `gamma` [0.01,9.99]. Defaults 0/0/1. |
| `GradientMapSettings` | `shadows`, `highlights` each `{red,green,blue}` finite [0,1]; `reversed` Boolean. Defaults black/white/false. |
| `GrainSettings` | `amount` [0,100], `size` [0.5,20], `roughness` [0,100], `seed` UInt32. Defaults 25/1.5/50/0. |
| `LayerShapeStyle` | `kind` Rectangle/Ellipse, `red`, `green`, `blue`, `cornerRadius` numbers. No shape-specific validation is called by `ProjectStore.validate`; do not silently claim stronger upstream constraints. |

Hierarchy validation (`LayerGroups.swift:31–49`) rejects duplicate IDs, missing/non-group parents, cycles, and image-bearing groups. A leaf may have 64 group ancestors; a group may have at most 63. Traversal groups records by `parentID` and preserves their array order as sibling order. Visibility inherits through ancestors. Folder masks multiply descendants while folders remain pass-through.

Live graph validation (`LiveLayerMask.swift:3–21`) follows every node's `maskSourceID` path and admits at most **256 nodes**, including the starting target. Missing nodes, repeated nodes, group endpoints and adjustment sources are rejected. Adjustment targets are permitted. The validator does not require the source to be a lower sibling or in the same folder. UI operations separately create/release contiguous clipping stacks (`LiveLayerMask.swift:27–62, 207–252`). A hidden or black source still supplies alpha; source opacity, transform, raster mask and upstream live links contribute. Deleting a source offers bake/cancel/unlink, and baking retains the target's raster mask and appearance.

`ProjectStore.swift:116–168, 216–231` limits the manifest to 4 MiB and each encoded asset to 512 MiB; assets must decode as one PNG frame. Versions 1–12 keep color depth at most 8. Version 13 may store a layer image as 16-bit RGBA; masks stay 8-bit. Each image raster stays 1–30000 per side and at most 100000000 pixels. Windows persistence and `validateDocument` allow a combined 500000000 image pixels across layers so Split to Layers can keep a max-size source plus four channel copies; mask pixels stay at a combined 100000000. A valid canvas may exceed 100 million pixels until an operation requiring a full raster/export enforces its own budget. Mac exchange of projects that use the higher combined image budget is unverified. Grayscale masks must be monochrome, 8-bit, no alpha, and not a CGImage mask (`LayerMask.swift:28–31`). Disabled masks are persisted. Asset and metadata files must resolve inside the package and be regular, non-symlink files. Windows reparse and replacement handling requires its own verified policy.

The save routine validates the full snapshot, encodes all assets, then asks Foundation to replace a staged directory package atomically. Windows cannot claim the same atomic-directory guarantee from two renames. A recoverable staged write with an explicit journal and interruption tests is required; power-loss durability and macOS exchange remain separate verification items.

## Windows reader through version 24

The dependency pin stays at the 1.0.4 contract above. The Windows reader also accepts versions 8–24 and writes the lowest version that can represent the document. A plain document still saves as version 7. Versions 1–7 decode with the same gates as before.

| Version | Additional content |
|---|---|
| 8 | Folder opacity other than 1, and document guides |
| 9 | Gaussian Blur, Motion Blur, and Add Noise adjustment layers |
| 10 | Text `colorRuns` |
| 11 | Text `fontRuns` |
| 12 | Text paragraph fields: `alignment`, `tracking`, `leading`, `boxSize`, or a non-regular `fontStyle` |
| 13 | A layer image stored as 16-bit RGBA PNG, or an HDR RGB/RGBA image stored as `<UUID>.exr`. EXR assets use scene-linear FLOAT channels with ZIP compression; the working pixels are extended-sRGB half floats. Masks stay 8-bit PNG. A lower version containing either deep representation is rejected. Documents with only 8-bit images stay on their previous version. |
| 14 | A rectangle or ellipse shape with a `stroke` object: `width` 0.1–500, and `red`, `green`, `blue` 0–1. The stroke is drawn inside the layer bounds. A lower version that carries a `stroke` is rejected, so an older reader never drops the outline silently. Shapes without a stroke stay on their previous version. |
| 15 | A document CMYK profile, stored as `cmyk.icc` with its name and SHA-256 digest in `cmykProfile` (details below). |
| 16 | Progressive Blur, Bloom / Glow, and RGB Split adjustment layers, stored with optional `filterLayerSettings`. |
| 17 | A rectangle shape with `smoothing: true`. A missing, null, or false value uses ordinary corners and does not raise the version. |
| 18 | A Windows animated GIF layer, described below. |
| 19 | A line with a non-default `lineStyle` or `lineCap`. The reader accepts these fields from version 15; Windows writes version 19 so older Windows readers do not silently discard them. |
| 20 | Editable Vignette adjustment layers and their nested settings, described below. |
| 21 | Editable Tonal Contrast adjustment layers and their nested settings, described below. |
| 22 | Editable Lens Effects adjustment layers and their nested settings, described below. |
| 23 | Editable Sharpen adjustment layers and their nested settings, described below. |
| 24 | Editable Reduce Noise adjustment layers and their nested settings, described below. |

A version 7 file that carries folder opacity other than 1, guides, or a blur/noise adjustment is rejected. Invert, Black & White, and Color Balance adjustments stay valid at version 7.

For line shapes, `lineStyle` is `Solid`, `Dashed`, `Long Dash`, `Dash Dot`, `Long Dash Dot`, or `Dotted`, and `lineCap` is `Round` or `Square`. Missing or null fields mean Solid and Round. Non-default values are written only for lines. Mac project exchange has not been verified.

Blend names keep the original 13, then append `Linear Burn`, `Linear Dodge`, `Soft Light`, `Hard Light`, `Vivid Light`, `Linear Light`, `Pin Light`, `Hard Mix`, `Exclusion`, `Subtract`, and `Divide`. A folder may store opacity 0–1 from version 8 and still has to stay in Normal. Its opacity multiplies descendants.

Additive fields do not raise the version by themselves: `effects`, base `text` without runs, and a line `shape` (`lineWidth`, `start`, `end`). A `stroke` on a rectangle or ellipse is version 14, as listed above. Windows saves raster-backed rectangles with `smoothing: true` in format v17, even when the current radius is zero or the rectangle is too small to show smoothing. The reader also accepts this flag in older manifests and keeps the cached pixels. Saving such a project upgrades it to v17. An enabled value on other shapes and non-Boolean values other than null are rejected. The radius stays in document pixels. Hidden effects keep their parameters. `colorRuns` and `fontRuns` use UTF-16 code-unit `location` and `length`. A text object without `boxSize` is point text, left aligned, with tracking 0 and leading 0 (automatic, 120% of the font size). `alignment` is `Left`, `Center`, or `Right`. `boxSize` is `{width, height}` in layer pixels, each side from 16 to 30000. `tracking` is −100 to 1000 and `leading` is 0 to 5000. `fontStyle` on the text object or a font run names an installed variant; `Regular` and `Normal` are omitted. These paragraph fields are written only when they differ from those defaults, and only then does the document become version 12. A lower version that still carries them is rejected. Guides are `{id, horizontal, position}` and are separate from the transient transform snap lines. Mac exchange of these fields remains unverified.

HDR asset preflight validates the EXR header and cumulative image budget before decoding. The regular-file, reparse-point and encoded 512 MiB asset checks also apply to EXR. The writer uses the existing stage/journal/backup transaction; an EXR codec failure cannot replace the destination package. Versions 1–17 remain supported, and HDR alone writes v13. The earlier Windows PNG-only v13 reader rejects `.exr` filenames instead of silently showing an SDR substitute. Upstream's EXR-from-v13 rule was checked at `1ea5eabac52108cc8a57846117290b0f5fdfc365`; this extension does not claim support for upstream's later format versions or verified Mac exchange.

## Windows filter adjustment layers (version 16)

Progressive Blur, Bloom / Glow, and RGB Split adjustment layers write version 16. Older documents remain on the lowest version that can represent them. A manifest below version 16 that carries those kinds or a `filterLayerSettings` object is rejected. Gaussian Blur, Motion Blur, and Add Noise stay on version 9.

`filterLayerSettings` is an object. Numeric ranges: `progressiveFrom`/`progressiveTo` 0–250, `bloomAmount` 0–100, `bloomRadius` 1–150, `rgbSplitDistance` 0–200, `rgbSplitBlur` 0–400, `rgbSplitAngle` −180–180, `rgbSplitReach` 1–100000. Booleans: `progressiveRadial`, `progressiveInverted`, `rgbSplitRadial`. Document points `progressiveStart`, `progressiveEnd`, and `rgbSplitCenter` may be omitted, or stored as `[x, y]` or `{x, y}`.

Bloom / Glow uses amount and radius. The destructive **Filters > Bloom** command keeps the earlier Windows strength/threshold pair; those fields are not `filterLayerSettings`. RGB Split and Bloom / Glow do not run on HDR pixels. Reciprocal Mac v16 exchange has not been verified.

## Windows CMYK profile extension (version 15)

A document with a CMYK proof/output profile writes version 15. Documents without one continue to write the lowest version needed by their existing features. The reader accepts versions 1–24. `colorSpace` remains `sRGB`; layer and mask assets retain their existing formats and meaning.

The optional top-level `cmykProfile` object contains `file` (exactly `cmyk.icc`), `name` (nonempty, at most 1024 characters), and `sha256` (64 lowercase hexadecimal digits). The ICC bytes live in that regular file at the package root, are limited to 16 MiB, and must match the digest. The profile must describe a CMYK output device with XYZ or Lab PCS and support both RGB conversion directions. Invalid, missing, oversized, mismatched or reparse-point assets fail loading before image decoding. A manifest below version 15 carrying this field is rejected. A version 15 manifest may omit it.

The existing staged save and recovery journal include this asset. Proof Colors on/off is transient tab state and is not serialized. RGB working pixels, selection behavior, and history restoration follow the existing contract. Older Windows readers reject version 15; reciprocal Mac profile exchange has not been verified.

## Windows animated GIF layers (version 18)

Windows saves an animated raster layer using its own `windowsGif` extension and raises the project version to 18. This prevents older Windows builds, which support at most version 17, from opening and silently dropping the animation. A document without animated layers keeps the lowest version that represents it. The extension is Windows-specific; exchange with the Mac application has not been verified.

`windowsGif` contains `selectedFrame` (zero-based) and a nonempty `frames` array of up to 4096 entries, each with `imageFile` and an integer `delayMs` from 0 to 655350. The selected frame uses the layer's normal `<UUID>.png` asset; other frames use `<UUID>.frame-<index>.png`. The selected image is the layer's current editable pixels; all frames share its transform, mask, opacity and effects. Each file is an 8-bit PNG. The normal cumulative image-pixel budget counts every frame once. Assets and indices are validated before the project is installed. Projects using the distinct Mac `gif` extension remain explicitly unsupported rather than silently discarding it.

## Windows Vignette adjustment layers (version 20)

A `Vignette` adjustment uses `filterLayerSettings.vignette`: `amount` 0–100, `color` with `red`/ `green`/ `blue` 0–1, `midpoint` 0–100, `roundness` −100–100, `feather` 0–100, and `highlights` 0–100. All six fields are required when the nested object is present. An absent or null object resolves to 35, black, 50, 100, 60 and 25 respectively. Values must be finite numbers in range.

The kind or nested object requires Windows version 20, including when the adjustment is hidden or its amount is zero. Earlier versions carrying either are rejected. Other documents keep their lowest required version. The effect frames the whole document, retains pixel coverage and uses ordinary adjustment masks, opacity and stacking. The existing destructive Vignette filter retains its separate behavior. Windows v20 is independent of upstream's format numbering; Mac exchange remains unverified.

## Windows Tonal Contrast adjustment layers (version 21)

A `Tonal Contrast` adjustment requires `filterLayerSettings.tonal` with finite numeric fields `amount` (0–100), `radius` (1–100 document pixels), and `shadows`, `midtones`, and `highlights` (−100–100). New layers use 50, 16, 40, 60, and 30 respectively. The kind or nested object requires Windows version 21; older projects remain readable. The existing destructive filter keeps its separate settings and behavior. Windows version 21 is independent of the Mac format and exchange has not been verified.

## Windows Lens Effects adjustment layers (version 22)

A `Lens Effects` adjustment requires `filterLayerSettings.lens`. Its `effect` is `Anamorphic Flare`, `Starburst`, `Mist`, `Prism`, or `Bokeh`; `bokehShape` is `Round`, `Hexagon`, `Oval`, or `Cat's Eye`. The object stores `threshold` (50–100), `flareAmount` (0–100), `flareLength` (1–100), `flareBlue` (0–100), `starAmount` (0–100), `starLength` (2–40), `starAngle` (−180–180), `starPoints` (4, 6, 8, 12, or 14), `mistStrength` and `mistSize` (0–100), `prismAmount` (0–100), `prismCopies` (integer 1–8), `prismOffset` (0–50), `prismAngle` (−180–180), `prismBlur` (0–100), Boolean `prismBothWays`, `bokehRadius` (0.5–6), and `bokehBrightness` and `bokehRing` (0–100). All numeric values must be finite. The kind or nested object requires Windows version 22. Older projects remain readable. The destructive filter keeps separate settings.

## Windows Sharpen adjustment layers (version 23)

A `Sharpen` adjustment requires `filterLayerSettings.sharpen` with finite `amount` (0–300 percent) and `radius` (0.1–20 pixels). The kind or nested object requires Windows version 23. Older projects remain readable. This Windows version is independent of the Mac format; reciprocal exchange has not been verified.

## Windows Reduce Noise adjustment layers (version 24)

A `Reduce Noise` adjustment requires `filterLayerSettings.reduceNoise` with finite `strength`, `details` and `color`, each 0–100. The kind or nested object requires Windows version 24. Only the settings are stored: the smoothed picture is computed again from the layers below. The nested names match the Mac settings, but the Windows version number is independent of the Mac format and reciprocal exchange has not been verified.
