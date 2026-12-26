// Command contracts from a19db9011282399785dc18efcfded904627bdcc2.
// Source predicates deliberately remain separate from Qt focus/modal policy.
#include "CommandRegistry.h"
#include <QAction>
#include <QApplication>
#include <QAbstractSpinBox>
#include <QClipboard>
#include <QComboBox>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QSettings>
#include <QTextEdit>
#include <QWidget>
#include <algorithm>
#include <set>
#include <stdexcept>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace compositor::ui {
bool canStartProjectOperation(const CommandState&s){return !s.projectBusy&&!s.importing&&!s.brushStroke&&!s.warpStroke&&!s.levels&&!s.showsNewDocument&&!s.showsImporter&&!s.renamingLayer&&!s.importError&&!s.adjustmentEditing;}
bool canSwitchProject(const CommandState&s){return !s.managing&&canStartProjectOperation(s)&&!s.hueSaturation&&!s.filterEdit&&!s.gradient&&!s.pixelMove&&!s.colorPicker;}
bool canUseHistory(const CommandState&s){return !s.projectBusy&&!s.importing&&!s.brushStroke&&!s.warpStroke&&!s.levels&&!s.showsNewDocument&&!s.showsImporter&&!s.renamingLayer&&!s.importError&&!s.transformEdit;}
bool canEditLayers(const CommandState&s){return s.document&&!s.brushStroke&&!s.warpStroke&&!s.projectBusy&&!s.importing&&!s.showsNewDocument&&!s.showsImporter&&!s.renamingLayer&&!s.transformEdit&&!s.crop&&!s.gradient&&!s.pixelMove&&!s.hueSaturation&&!s.levels&&!s.filterEdit&&!s.adjustmentEditing;}
bool canPaint(const CommandState&s){return canEditLayers(s)&&s.singleSelected&&s.activeLayer&&(!s.group||s.maskSelected)&&(!s.selection||!s.selectionEmpty)&&s.effectiveVisible&&(!s.maskSelected||(s.mask&&s.maskEnabled))&&(s.maskSelected||!s.adjustmentLayer);}
bool canCopyPixels(const CommandState&s){return canEditLayers(s)&&s.activeLayer&&(!s.group||s.maskSelected)&&(!s.selection||!s.selectionEmpty)&&(s.maskSelected?s.mask:s.asset);}
bool canAdjustColors(const CommandState&s){return !s.levels&&!s.filterEdit&&s.document&&s.activeLayer&&!s.projectBusy&&!s.importing&&!s.brushStroke&&!s.pixelMove&&!s.renamingLayer&&!s.showsNewDocument&&!s.showsImporter&&s.singleSelected&&!s.group&&!s.maskSelected&&s.asset&&s.effectiveVisible&&(!s.selection||!s.selectionEmpty);}
bool canInvert(const CommandState&s){return s.document&&s.activeLayer&&!s.projectBusy&&!s.importing&&!s.brushStroke&&!s.pixelMove&&!s.renamingLayer&&!s.showsNewDocument&&!s.showsImporter&&s.singleSelected&&(!s.group||s.maskSelected)&&s.effectiveVisible&&(!s.selection||!s.selectionEmpty)&&(s.maskSelected?s.mask&&s.maskEnabled:s.asset);}

bool commandEnabled(CommandGate gate,const CommandState&s){
    // Modal widgets own the key window. Busy/import state also blocks native
    // settings/tool dispatch even where a Swift menu relies on modal routing.
    if(s.modalDialog&&gate!=CommandGate::Always)return false;
    const bool editable=canEditLayers(s),selected=s.selection&&!s.selectionEmpty;
    switch(gate){
    case CommandGate::Always:return true;
    case CommandGate::ProjectStart:return canStartProjectOperation(s)&&!s.managing;
    case CommandGate::WorkspaceSwitch:return canSwitchProject(s);
    case CommandGate::DocumentOperation:return s.document&&canStartProjectOperation(s)&&!s.managing;
    case CommandGate::Import:return !s.projectBusy&&!s.levels&&!s.showsBusy&&!s.importing&&!s.showsNewDocument;
    case CommandGate::Document:return s.document;
    case CommandGate::Undo:return canUseHistory(s)&&(s.historyUndo||s.gradient);
    case CommandGate::Redo:return canUseHistory(s)&&s.historyRedo;
    case CommandGate::Layers:return editable;
    case CommandGate::ActiveLayer:return editable&&s.activeLayer;
    case CommandGate::HdrLayer:return editable&&s.activeLayer&&s.singleSelected&&s.hdrLayer&&!s.maskSelected;
    case CommandGate::ConvertToSixteenBit:return editable&&!s.lassoDraft&&s.canConvertToSixteenBit;
    case CommandGate::ConvertToEightBit:return editable&&!s.lassoDraft&&s.canConvertToEightBit;
    case CommandGate::SingleLayer:return editable&&s.singleSelected&&s.activeLayer;
    case CommandGate::Duplicate:return canCopyPixels(s)||(!s.selection&&editable&&s.activeLayer&&!s.group);
    case CommandGate::Parent:return editable&&s.activeLayer&&s.hasParent;
    case CommandGate::MoveUp:return editable&&s.canMoveUp;
    case CommandGate::MoveDown:return editable&&s.canMoveDown;
    case CommandGate::Merge:return editable&&s.canMerge;
    case CommandGate::Clipping:return editable&&s.canToggleClipping;
    case CommandGate::OtherProject:return editable&&s.activeLayer;
    case CommandGate::Mask:return editable&&s.singleSelected&&s.activeLayer&&s.mask;
    case CommandGate::AddMask:return editable&&s.singleSelected&&s.activeLayer&&!s.mask;
    case CommandGate::ImageAlpha:return editable&&s.asset;
    case CommandGate::Selection:return editable&&s.selection;
    case CommandGate::ModifySelection:return editable&&selected&&!s.lassoDraft;
    case CommandGate::Copy:return canCopyPixels(s)||(editable&&s.activeLayer&&!s.selection&&!s.maskSelected);
    case CommandGate::LayerViaCopy:return s.selection?canCopyPixels(s):editable&&s.activeLayer;
    case CommandGate::Cut:return s.selection&&canCopyPixels(s);
    case CommandGate::CopyMerged:return editable&&(!s.selection||!s.selectionEmpty)&&s.renderHasPixels;
    case CommandGate::Paste:return editable&&s.clipboardImage;
    case CommandGate::Paint:return canPaint(s);
    case CommandGate::Clear:return s.selection&&canPaint(s);
    case CommandGate::Invert:return !s.warpStroke&&!s.levels&&!s.hueSaturation&&!s.filterEdit&&!s.adjustmentEditing&&canInvert(s);
    case CommandGate::Adjust:return !s.warpStroke&&!s.hueSaturation&&!s.adjustmentEditing&&canAdjustColors(s);
    case CommandGate::NewAdjustment:return editable;
    case CommandGate::EditAdjustment:return editable&&s.activeLayer&&s.adjustmentLayer;
    case CommandGate::ContentAwareFill:return !s.warpStroke&&!s.hueSaturation&&canAdjustColors(s)&&selected;
    case CommandGate::Transform:return editable&&s.transformable;
    case CommandGate::TransformDraft:return (editable&&s.transformable)||(s.transformEdit&&!s.projectBusy&&!s.importing&&!s.brushStroke&&!s.warpStroke);
    case CommandGate::TransformControls:return s.document&&s.moveTool;
    case CommandGate::ShapeStyle:return editable&&s.activeLayer&&s.shape;
    case CommandGate::Tool:return !s.projectBusy&&!s.importing&&!s.brushStroke&&!s.warpStroke&&!s.levels;
    case CommandGate::Palette:return !s.projectBusy&&!s.importing&&!s.brushStroke;
    case CommandGate::ApplyTransform:return s.transformEdit&&!s.projectBusy&&!s.importing;
    case CommandGate::ApplyGradient:return s.gradient&&!s.projectBusy&&!s.importing;
    case CommandGate::ApplyCrop:return s.crop&&canStartProjectOperation(s);
    case CommandGate::RepeatLastFilter:return s.repeatLastFilter&&!s.warpStroke&&!s.hueSaturation&&!s.adjustmentEditing;
    }
    return false;
}

const std::vector<CommandSpec>& commandCatalog(){
    static const auto catalog=[](){
        using C=CommandClass;using G=CommandGate;using P=CommandPreparation;using T=TextCommand;
        std::vector<CommandSpec> list;
        auto add=[&](const char*id,const char*menu,const char*label,const char*key,C category,G gate,P preparation,const char*source,T text=T::None){list.push_back({QString::fromUtf8(id),QString::fromUtf8(menu),QString::fromUtf8(label),QString::fromUtf8(key),category,gate,preparation,text,QString::fromUtf8(source)});};
        add("file.new","File","New Canvas…","Ctrl+N",C::Workspace,G::WorkspaceSwitch,P::ProjectOperation,"Compositor/Document/ProjectWorkspace.swift:53");
        add("file.open","File","Open Project…","Ctrl+O",C::Workspace,G::WorkspaceSwitch,P::ProjectOperation,"Compositor/Document/ProjectWorkspace.swift:59");
        add("file.clear_recent","Open Recent","Clear Menu","",C::Application,G::Always,P::None,"Compositor/CompositorApp.swift (73dc0f4)");
        add("file.import","File","Import Image…","",C::Document,G::Import,P::None,"Compositor/CompositorApp.swift:58");
        add("file.focus_stack","File","Focus Stack Images…","",C::Document,G::Import,P::ProjectOperation,"Windows addition (issue #24)");
        add("file.export","File","Export Image…","Ctrl+Shift+E",C::Document,G::DocumentOperation,P::ProjectOperation,"Compositor/CompositorApp.swift:68");
        add("file.save","File","Save Project","Ctrl+S",C::Document,G::DocumentOperation,P::ProjectOperation,"Compositor/CompositorApp.swift:62");
        add("file.save_as","File","Save Project As…","Ctrl+Shift+S",C::Document,G::DocumentOperation,P::ProjectOperation,"Compositor/CompositorApp.swift:64");
        add("file.close","File","Close Project","Ctrl+W",C::Workspace,G::WorkspaceSwitch,P::ProjectOperation,"Compositor/Document/ProjectWorkspace.swift:107");
        add("app.exit","File","Exit","Alt+F4",C::Application,G::WorkspaceSwitch,P::None,"Compositor/IO/CompositorApplicationDelegate.swift:39");
        add("app.about","Help","About Compositor","",C::Application,G::Always,P::None,"Native Windows application information");
        add("help.check_updates","Help","Check for Updates…","",C::Application,G::Always,P::None,"Windows signed development updater");
        add("help.whats_new","Help","What's New","",C::Application,G::Always,P::None,"Bundled notes for the installed version");
        add("edit.undo","Edit","Undo","Ctrl+Z",C::Document,G::Undo,P::None,"Compositor/Document/EditorSession.swift:444",T::Undo);
        add("edit.redo","Edit","Redo","Ctrl+Shift+Z",C::Document,G::Redo,P::None,"Compositor/Document/EditorSession.swift:444",T::Redo);
        add("clipboard.cut","Clipboard","Cut","Ctrl+X",C::Pixels,G::Cut,P::FinishAppearance,"Compositor/CompositorApp.swift:113",T::Cut);
        add("clipboard.copy","Clipboard","Copy","Ctrl+C",C::Pixels,G::Copy,P::None,"Compositor/CompositorApp.swift:120",T::Copy);
        add("clipboard.paste","Clipboard","Paste","Ctrl+V",C::Pixels,G::Paste,P::FinishAppearance,"Compositor/CompositorApp.swift:127",T::Paste);
        add("clipboard.paste_in_place","Clipboard","Paste in Place","Ctrl+Shift+V",C::Pixels,G::Paste,P::FinishAppearance,"Windows layer clipboard (issue #212)");
        add("clipboard.copy_merged","Clipboard","Copy Merged","Ctrl+Shift+C",C::Pixels,G::CopyMerged,P::None,"Compositor/Document/SelectionClipboard.swift:55");
        add("layer.via_copy","Clipboard","Layer via Copy","Ctrl+J",C::Layer,G::LayerViaCopy,P::FinishAppearance,"Compositor/CompositorApp.swift:228");
        add("pixels.clear","Clipboard","Clear","",C::Pixels,G::Clear,P::FinishAppearance,"Compositor/CompositorApp.swift:149");
        add("selection.all","Select","All","Ctrl+A",C::Selection,G::Layers,P::None,"Compositor/Document/Selection.swift:230",T::SelectAll);
        add("selection.deselect","Select","Deselect","Ctrl+D",C::Selection,G::Selection,P::FinishAppearance,"Compositor/CompositorApp.swift:162");
        add("selection.inverse","Select","Inverse","Ctrl+Shift+I",C::Selection,G::Selection,P::FinishAppearance,"Compositor/CompositorApp.swift:164");
        add("selection.expand","Select","Expand…","",C::Selection,G::ModifySelection,P::FinishAppearance,"Compositor/Document/Selection.swift:274");
        add("selection.contract","Select","Contract…","",C::Selection,G::ModifySelection,P::FinishAppearance,"Compositor/Document/Selection.swift:274");
        add("pixels.fill","Image","Fill…","",C::Pixels,G::Paint,P::FinishAppearance,"Compositor/Document/SelectionEdits.swift:35");
        add("pixels.invert","Image","Invert","Ctrl+I",C::Pixels,G::Invert,P::CommitTransformAndGradient,"Compositor/Document/SelectionEdits.swift:77");
        add("image.trim","Image","Trim","",C::Document,G::DocumentOperation,P::FinishAppearance,"Compositor/Document/Canvas.swift");
        add("image.rotate_clockwise","Image","Rotate 90° Clockwise","",C::Document,G::DocumentOperation,P::FinishAppearance,"Windows canvas rotation (issue #20)");
        add("image.rotate_counterclockwise","Image","Rotate 90° Counterclockwise","",C::Document,G::DocumentOperation,P::FinishAppearance,"Windows canvas rotation (issue #20)");
        add("selection.feather","Select","Feather…","",C::Selection,G::ModifySelection,P::FinishAppearance,"Compositor/Document/Selection.swift");
        add("selection.color_range","Select","Color Range…","",C::Selection,G::ModifySelection,P::FinishAppearance,"Compositor/Document/Selection.swift");
        add("view.guides","View","Guides","",C::View,G::Always,P::None,"Compositor/Document/Guides.swift");
        add("view.distances","View","Distances","",C::View,G::Document,P::None,"Compositor/Document/LayerDistances.swift");
        add("view.show_extras","View","Show Extras","Ctrl+H",C::View,G::Document,P::None,"Compositor/Document/Selection.swift");
        add("view.mac_title_bar","Appearance","Mac-style title bar","",C::View,G::Always,P::None,"Windows title bar preference");
        add("view.snap","View","Snap","",C::View,G::Always,P::None,"Compositor/Document/Guides.swift");
        add("view.layout_grid","View","Layout Grid","",C::View,G::Document,P::None,"Windows layout grid (issue #11)");
        add("view.grid_settings","View","Grid Settings…","",C::View,G::Document,P::None,"Windows layout grid (issue #11)");
        add("view.snap_grid","Snap To","Grid","",C::View,G::Always,P::None,"Windows layout grid (issue #11)");
        add("view.snap_guides","Snap To","Guides","",C::View,G::Always,P::None,"Windows layout grid (issue #11)");
        add("view.snap_layer_edges","Snap To","Layer Edges","",C::View,G::Always,P::None,"Windows layout grid (issue #11)");
        add("view.snap_layer_centers","Snap To","Layer Centers","",C::View,G::Always,P::None,"Windows layout grid (issue #11)");
        add("view.snap_document_edges","Snap To","Document Edges","",C::View,G::Always,P::None,"Windows layout grid (issue #11)");
        add("view.snap_document_center","Snap To","Document Center","",C::View,G::Always,P::None,"Windows layout grid (issue #11)");
        add("layer.text","Layer","Text Layer…","",C::Layer,G::Layers,P::FinishAppearance,"Compositor/Document/Text.swift");
        add("help.shortcuts","Help","Keyboard Shortcuts…","",C::Application,G::Always,P::None,"Windows shortcut window");
        add("help.mcp","Help","MCP Control…","",C::Application,G::Always,P::None,"Windows MCP control window");
        add("help.command_palette","Help","Command Palette…","Ctrl+Shift+P",C::Application,G::Always,P::None,"Windows command search");
        add("view.fit","View","Fit Canvas","Ctrl+0",C::View,G::Document,P::None,"Compositor/CompositorApp.swift:87");
        add("view.actual","View","Actual Pixels","Ctrl+1",C::View,G::Document,P::None,"Compositor/CompositorApp.swift:88");
        add("view.pixel_grid","View","Pixel Grid","",C::View,G::Always,P::None,"Compositor/CompositorApp.swift:93");
        add("view.cmyk_proof","CMYK","Proof Colors","",C::View,G::Layers,P::None,"Windows CMYK proofing");
        add("view.cmyk_profile","CMYK","Load Profile…","",C::View,G::Layers,P::None,"Windows CMYK document profile");
        add("view.rulers","View","Rulers","Ctrl+R",C::View,G::Always,P::None,"Windows canvas rulers");
        add("view.canvas_only","View","Canvas-Only Full Screen","F11",C::View,G::Document,P::None,"Windows canvas-only full screen (issue #12)");
        add("canvas.size","Canvas","Canvas Size…","Ctrl+Alt+C",C::Document,G::DocumentOperation,P::ProjectOperation,"Compositor/CompositorApp.swift:196");
        add("canvas.image_size","Canvas","Image Size…","Ctrl+Alt+I",C::Document,G::DocumentOperation,P::ProjectOperation,"Compositor/CompositorApp.swift:199");
        add("canvas.flip_horizontal","Canvas","Flip Canvas Horizontally","",C::Document,G::Layers,P::FinishAppearance,"Compositor/CompositorApp.swift:204");
        add("canvas.flip_vertical","Canvas","Flip Canvas Vertically","",C::Document,G::Layers,P::FinishAppearance,"Compositor/CompositorApp.swift:206");
        add("canvas.crop_tool","Canvas","Crop Tool","",C::Tool,G::Tool,P::None,"Compositor/Document/EditorSession.swift:282");
        add("crop.apply","Canvas","Apply Crop","",C::Pending,G::ApplyCrop,P::None,"Compositor/Document/Crop.swift:187");
        add("crop.cancel","Canvas","Cancel Crop","",C::Pending,G::ApplyCrop,P::None,"Compositor/Document/Crop.swift:178");
        add("layer.new","Layer","New Layer","Ctrl+Shift+N",C::Layer,G::Layers,P::FinishAppearance,"Compositor/CompositorApp.swift:241");
        add("layer.duplicate","Layer","Duplicate Layer","Ctrl+Shift+J",C::Layer,G::Duplicate,P::FinishAppearance,"Compositor/CompositorApp.swift:228");
        add("layer.convert_hdr","Layer","Convert HDR to 16-Bit…","",C::Layer,G::HdrLayer,P::None,"HDR workflow (issue #29)");
        add("layer.convert_16bit","Layer","Convert to 16-Bit","",C::Layer,G::ConvertToSixteenBit,P::None,"Compositor/Document/DeepLayers.swift@de0a43d");
        add("layer.convert_8bit","Layer","Convert to 8-Bit","",C::Layer,G::ConvertToEightBit,P::None,"Compositor/Document/DeepLayers.swift@de0a43d");
        add("layer.rename","Layer","Rename Layer…","",C::Layer,G::ActiveLayer,P::FinishAppearance,"Compositor/CompositorApp.swift:243");
        add("layer.delete","Layer","Delete Layer","",C::Layer,G::ActiveLayer,P::FinishAppearance,"Compositor/CompositorApp.swift:263");
        add("layer.raise","Layer","Raise Layer","Ctrl+]",C::Layer,G::MoveUp,P::FinishAppearance,"Compositor/CompositorApp.swift:249");
        add("layer.lower","Layer","Lower Layer","Ctrl+[",C::Layer,G::MoveDown,P::FinishAppearance,"Compositor/CompositorApp.swift:251");
        add("layer.new_group","Layer","New Group","",C::Layer,G::Layers,P::FinishAppearance,"Compositor/Document/LayerGroups.swift");
        add("layer.group","Layer","Group Selected","Ctrl+G",C::Layer,G::Layers,P::FinishAppearance,"Compositor/CompositorApp.swift:237");
        add("layer.ungroup","Layer","Ungroup","Shift+Ctrl+G",C::Layer,G::Layers,P::FinishAppearance,"Compositor/Document/LayerGroups.swift");
        add("layer.move_out","Layer","Move Out of Group","",C::Layer,G::Parent,P::FinishAppearance,"Compositor/CompositorApp.swift:239");
        add("layer.clipping","Layer","Create / Release Clipping Mask","Ctrl+Alt+G",C::Layer,G::Clipping,P::FinishAppearance,"Compositor/CompositorApp.swift:232");
        add("layer.merge","Layer","Merge Layers","Ctrl+E",C::Layer,G::Merge,P::FinishAppearance,"Compositor/CompositorApp.swift:254");
        add("layer.copy_project","Layer","Copy Layer to Project…","",C::Workspace,G::OtherProject,P::FinishAppearance,"Compositor/Document/ProjectWorkspace.swift:158");
        const char* effectLabels[]{"Stroke","Drop Shadow","Color Overlay","Inner Shadow","Outer Glow","Inner Glow"};
        const char* effectIds[]{"layer.effect.stroke","layer.effect.drop_shadow","layer.effect.color_overlay","layer.effect.inner_shadow","layer.effect.outer_glow","layer.effect.inner_glow"};
        for(int i=0;i<6;++i)add(effectIds[i],"Effects",effectLabels[i],"",C::Layer,G::SingleLayer,P::FinishAppearance,"Windows layer effects");
        const char*maskLabels[]{"Add White Mask (Reveal Selection)","Add Black Mask (Hide Selection)","Reveal All","Hide All","Enable / Disable Mask","Link / Unlink Mask","Delete Mask","Edit Image","Edit Mask","Select Image Alpha","Select Mask Black Areas"};
        const char*maskIds[]{"mask.add_white","mask.add_black","mask.reveal_all","mask.hide_all","mask.enabled","mask.linked","mask.delete","mask.edit_image","mask.edit_mask","mask.load_alpha","mask.load_black"};
        for(int i=0;i<11;++i)add(maskIds[i],"Mask",maskLabels[i],"",C::Layer,i<4?G::AddMask:i==7?G::SingleLayer:i==9?G::ImageAlpha:G::Mask,P::None,"Compositor/Document/LayerMask.swift:221");
        add("transform.free","Transform","Free Transform","Ctrl+T",C::Layer,G::Transform,P::FinishAppearance,"Compositor/CompositorApp.swift:226");
        add("transform.distort","Transform","Distort","",C::Layer,G::TransformDraft,P::FinishAppearance,"Compositor/Document/Distort.swift:188");
        add("transform.draft_flip_horizontal","Transform Options","Flip H","",C::Layer,G::TransformDraft,P::FinishAppearance,"Compositor/Document/EditorSession.swift:310");
        add("transform.draft_flip_vertical","Transform Options","Flip V","",C::Layer,G::TransformDraft,P::FinishAppearance,"Compositor/Document/EditorSession.swift:310");
        add("transform.apply","Transform","Apply Transform","",C::Pending,G::ApplyTransform,P::None,"Compositor/Rendering/EditorCanvas.swift:1496");
        add("transform.cancel","Transform","Cancel Transform","",C::Pending,G::ApplyTransform,P::None,"Compositor/Rendering/EditorCanvas.swift:1493");
        add("transform.flip_horizontal","Transform","Flip Layer Horizontally","",C::Layer,G::Transform,P::FinishAppearance,"Compositor/CompositorApp.swift:257");
        add("transform.flip_vertical","Transform","Flip Layer Vertically","",C::Layer,G::Transform,P::FinishAppearance,"Compositor/CompositorApp.swift:259");
        add("transform.scale","Transform","Scale…","",C::Layer,G::TransformDraft,P::FinishAppearance,"Compositor/Document/EditorSession.swift:246");
        const char*adjustments[]{"Hue/Saturation…","Levels…","Curves…","Exposure…","Gradient Map…","Grain…","Invert…","Black and White…","Color Balance…","Gaussian Blur…","Motion Blur…","Add Noise…","Progressive Blur…","Bloom / Glow…","RGB Split…"};
        const char*slugs[]{"hue_saturation","levels","curves","exposure","gradient_map","grain","invert","black_white","color_balance","gaussian","motion","noise","progressive","bloom_glow","rgb_split"};
        for(int i=0;i<15;++i){auto id=QString("adjust.%1").arg(slugs[i]).toUtf8();add(id.constData(),"Adjustments",adjustments[i],i==0?"Ctrl+U":i==1?"Ctrl+L":i==2?"Ctrl+M":"",C::Adjustment,G::Adjust,P::CommitTransformAndGradient,"Compositor/Document/HueSaturation.swift:414");id=QString("adjust.new.%1").arg(slugs[i]).toUtf8();add(id.constData(),"New Adjustment Layer",adjustments[i],"",C::Adjustment,G::NewAdjustment,P::FinishAppearance,"Compositor/CompositorApp.swift:217");}
        add("adjust.new.vignette","New Adjustment Layer","Vignette…","",C::Adjustment,G::NewAdjustment,P::FinishAppearance,"Compositor/Document/LayerAdjustment.swift");
        add("adjust.new.tonal_contrast","New Adjustment Layer","Tonal Contrast…","",C::Adjustment,G::NewAdjustment,P::FinishAppearance,"Compositor/Document/LayerAdjustment.swift");
        add("adjust.new.sharpen","New Adjustment Layer","Sharpen…","",C::Adjustment,G::NewAdjustment,P::FinishAppearance,"Compositor/Document/LayerAdjustment.swift");
        add("adjust.new.reduce_noise","New Adjustment Layer","Reduce Noise…","",C::Adjustment,G::NewAdjustment,P::FinishAppearance,"Compositor/Document/LayerAdjustment.swift");
        add("adjust.new.lens_effects","New Adjustment Layer","Lens Effects…","",C::Adjustment,G::NewAdjustment,P::FinishAppearance,"Compositor/Document/LayerAdjustment.swift");
        add("adjust.edit","Adjustments","Edit Adjustment Layer…","",C::Adjustment,G::EditAdjustment,P::FinishAppearance,"Compositor/CompositorApp.swift:222");
        add("filter.last","Filters","Last Filter","Ctrl+Alt+F",C::Adjustment,G::RepeatLastFilter,P::CommitTransformAndGradient,"Compositor/Document/Filters.swift:541");
        const char*filters[]{"Gaussian Blur…","Motion Blur…","Add Noise…","Lens Correction…","Content-Aware Fill…","Vignette…","Bloom…","Tonal Contrast…","Dither…","Scanlines…","Camera Raw Filter…","Remove Background…","Progressive Blur…","RGB Split…","Lens Effects\u2026","Sharpen…","Reduce Noise…","Rim Light…","Volumetric Light…"};
        const char*filterIds[]{"filter.gaussian","filter.motion","filter.noise","filter.lens","filter.content_aware","filter.vignette","filter.bloom","filter.tonal","filter.dither","filter.scanlines","filter.camera_raw","filter.subject","filter.progressive","filter.rgb_split","filter.lens_effects","filter.sharpen","filter.reduce_noise","filter.rim_light","filter.volumetric_light"};
        for(int i=0;i<19;++i)add(filterIds[i],"Filters",filters[i],i==4?"Shift+Delete":"",C::Adjustment,i==4?G::ContentAwareFill:G::Adjust,P::CommitTransformAndGradient,"Compositor/Document/Filters.swift:299");
        const char*toolLabels[]{"Move (V)","Hand (H)","Marquee (M)","Lasso (L)","Polygon","Wand (W)","Brush (B)","Eraser (E)","Clone (S)","Heal (J)","Retouch (R)","Gradient (G)","Shape (U)","Crop (C)","Eyedropper (I)","Zoom (Z)","Type (T)"};
        const char*toolIds[]{"move","hand","marquee","lasso","polygon","wand","brush","eraser","clone","heal","retouch","gradient","shape","crop","eyedropper","zoom","type"};
        const char*toolKeys[]{"V","H","M","L","","W","B","E","S","J","R","G","U","C","I","Z","T"};
        for(int i=0;i<17;++i){auto id=QString("tool.%1").arg(toolIds[i]).toUtf8();add(id.constData(),"Tools",toolLabels[i],toolKeys[i],C::Tool,G::Tool,P::None,"Compositor/Rendering/EditorCanvas.swift:1520");}
        add("palette.foreground","Tools","Foreground","",C::Tool,G::Palette,P::None,"Compositor/Document/ColorPalette.swift:25");
        add("palette.background","Tools","Background","",C::Tool,G::Palette,P::None,"Compositor/Document/ColorPalette.swift:25");
        add("palette.swap","Tools","Swap (X)","X",C::Tool,G::Palette,P::None,"Compositor/Document/ColorPalette.swift:25");
        add("palette.defaults","Tools","Default (D)","D",C::Tool,G::Palette,P::None,"Compositor/Document/ColorPalette.swift:25");
        add("gradient.apply","Drawing Options","Apply Gradient","",C::Pending,G::ApplyGradient,P::None,"Compositor/Rendering/EditorCanvas.swift:1485");
        add("gradient.cancel","Drawing Options","Cancel Gradient","",C::Pending,G::ApplyGradient,P::None,"Compositor/Rendering/EditorCanvas.swift:1482");
        add("shape.style","Drawing Options","Update Shape Style","",C::Layer,G::ShapeStyle,P::FinishAppearance,"Compositor/Document/ShapeTool.swift");
        return list;
    }();
    return catalog;
}
namespace {
QString normalized(QString value){return value.remove('&').trimmed();}
QString portable(const QKeySequence& key){return key.toString(QKeySequence::PortableText);}
// Labels such as "Type (T)" carry the shipped key; replace that suffix with the effective key, or drop it when cleared.
QString hinted(const QString& text,const QList<QKeySequence>& defaults,const QList<QKeySequence>& keys){
    if(defaults.isEmpty())return text;const auto suffix=" ("+portable(defaults.front())+")";if(!text.endsWith(suffix))return text;
    return text.chopped(suffix.size())+(keys.isEmpty()?QString{}:" ("+keys.front().toString(QKeySequence::NativeText)+")");
}
QString displayShortcut(const QAction& action){
    const auto keys=action.shortcuts();
    return keys.isEmpty()?QString{}:keys.front().toString(QKeySequence::PortableText);
}
bool clipboardHasText(){const auto*mime=QApplication::clipboard()->mimeData();return mime&&mime->hasText();}
QWidget* textEditor(QWidget* widget){
    for(auto* item=widget;item;item=item->parentWidget()){
        if(qobject_cast<QLineEdit*>(item)||qobject_cast<QTextEdit*>(item)||qobject_cast<QPlainTextEdit*>(item))return item;
        if(auto* spin=qobject_cast<QAbstractSpinBox*>(item))return spin->findChild<QLineEdit*>();
        if(auto* combo=qobject_cast<QComboBox*>(item);combo&&combo->isEditable())return combo->lineEdit();
    }return nullptr;
}
bool textEnabled(QWidget* widget,TextCommand command){
    if(auto*line=qobject_cast<QLineEdit*>(widget)){switch(command){case TextCommand::Undo:return !line->isReadOnly()&&line->isUndoAvailable();case TextCommand::Redo:return !line->isReadOnly()&&line->isRedoAvailable();case TextCommand::Cut:return !line->isReadOnly()&&line->hasSelectedText();case TextCommand::Copy:return line->hasSelectedText();case TextCommand::Paste:return !line->isReadOnly()&&clipboardHasText();case TextCommand::SelectAll:return !line->text().isEmpty();default:return false;}}
    auto rich=qobject_cast<QTextEdit*>(widget);auto plain=qobject_cast<QPlainTextEdit*>(widget);if(!rich&&!plain)return false;
    const auto*doc=rich?rich->document():plain->document();const bool readOnly=rich?rich->isReadOnly():plain->isReadOnly();const bool selected=rich?rich->textCursor().hasSelection():plain->textCursor().hasSelection();
    switch(command){case TextCommand::Undo:return !readOnly&&doc->isUndoAvailable();case TextCommand::Redo:return !readOnly&&doc->isRedoAvailable();case TextCommand::Cut:return !readOnly&&selected;case TextCommand::Copy:return selected;case TextCommand::Paste:return !readOnly&&clipboardHasText();case TextCommand::SelectAll:return !doc->isEmpty();default:return false;}
}
bool dispatchText(QWidget* widget,TextCommand command){
    if(!widget||command==TextCommand::None)return false;
    if(!textEnabled(widget,command))return true;
    auto invoke=[&](auto* text){switch(command){case TextCommand::Undo:text->undo();break;case TextCommand::Redo:text->redo();break;case TextCommand::Cut:text->cut();break;case TextCommand::Copy:text->copy();break;case TextCommand::Paste:text->paste();break;case TextCommand::SelectAll:text->selectAll();break;default:break;}};
    if(auto*line=qobject_cast<QLineEdit*>(widget))invoke(line);else if(auto*rich=qobject_cast<QTextEdit*>(widget))invoke(rich);else if(auto*plain=qobject_cast<QPlainTextEdit*>(widget))invoke(plain);return true;
}
bool documentHistoryTextCommand(TextCommand command){return command==TextCommand::Undo||command==TextCommand::Redo;}
TextCommand shortcutTextCommand(const QKeyEvent& e){
    const auto key=e.key();const auto mods=e.modifiers();
    if((mods&Qt::ControlModifier)&&(mods&~(Qt::ControlModifier|Qt::ShiftModifier))==Qt::NoModifier){
        if(key==Qt::Key_Z)return (mods&Qt::ShiftModifier)?TextCommand::Redo:TextCommand::Undo;
        if(key==Qt::Key_Y&&!(mods&Qt::ShiftModifier))return TextCommand::Redo;
    }
    return TextCommand::None;
}
}
const CommandSpec* commandSpec(const QString& menu,const QString& label){const auto m=normalized(menu),l=normalized(label);const auto&items=commandCatalog();auto it=std::find_if(items.begin(),items.end(),[&](const CommandSpec&s){return s.menu==m&&s.label==l;});return it==items.end()?nullptr:&*it;}
const CommandSpec* commandSpecById(const QString& id){const auto&items=commandCatalog();auto it=std::find_if(items.begin(),items.end(),[&](const CommandSpec&s){return s.id==id;});return it==items.end()?nullptr:&*it;}
std::vector<CommandListItem> filterCommands(const std::vector<CommandListItem>& items,const QString& query){
    const auto needle=query.trimmed();
    std::vector<CommandListItem> prefix,rest;
    for(const auto& item:items){
        if(item.id=="help.command_palette")continue;
        if(!needle.isEmpty()){
            const bool matches=item.label.contains(needle,Qt::CaseInsensitive)||item.menu.contains(needle,Qt::CaseInsensitive)||item.id.contains(needle,Qt::CaseInsensitive);
            if(!matches)continue;
            if(item.label.startsWith(needle,Qt::CaseInsensitive)){prefix.push_back(item);continue;}
        }
        rest.push_back(item);
    }
    prefix.insert(prefix.end(),rest.begin(),rest.end());
    return prefix;
}
bool isTextEditingWidget(QWidget*widget){return textEditor(widget)!=nullptr;}
bool bracketKeysNeedAltGr(){
    if(const auto forced=qApp?qApp->property("bracketKeysNeedAltGr"):QVariant();forced.isValid())return forced.toBool();
    const auto layout=GetKeyboardLayout(0);
    // The high byte of VkKeyScanExW holds the modifiers: 0 is none, 6 is Ctrl+Alt, which is AltGr.
    const auto needs=[layout](wchar_t character,int modifiers){const auto key=VkKeyScanExW(character,layout);return key!=-1&&HIBYTE(key)==modifiers;};
    return needs(L'[',6)&&needs(L']',6)&&needs(L',',0)&&needs(L';',0);
}
int brushSizeKey(const QKeyEvent&e){
    int key=e.key();
    if(bracketKeysNeedAltGr()){const bool shifted=e.modifiers()==Qt::ShiftModifier;if(key==(shifted?Qt::Key_Question:Qt::Key_Comma))key=shifted?Qt::Key_BraceLeft:Qt::Key_BracketLeft;else if(key==(shifted?Qt::Key_Period:Qt::Key_Semicolon))key=shifted?Qt::Key_BraceRight:Qt::Key_BracketRight;}
    return key==Qt::Key_BracketLeft||key==Qt::Key_BracketRight||key==Qt::Key_BraceLeft||key==Qt::Key_BraceRight?key:-1;
}
bool reservesTextShortcut(const QKeyEvent&e){
    const auto key=e.key();const auto mods=e.modifiers();
    if(key==Qt::Key_Delete||key==Qt::Key_Backspace||key==Qt::Key_Left||key==Qt::Key_Right||key==Qt::Key_Up||key==Qt::Key_Down||key==Qt::Key_Home||key==Qt::Key_End||key==Qt::Key_Return||key==Qt::Key_Enter)return true;
    if((mods&~Qt::ShiftModifier)==Qt::NoModifier)return key>=Qt::Key_Space&&key<=Qt::Key_AsciiTilde;
    if((mods&Qt::ControlModifier)&&(mods&~(Qt::ControlModifier|Qt::ShiftModifier))==Qt::NoModifier)return key==Qt::Key_A||key==Qt::Key_C||key==Qt::Key_X||key==Qt::Key_V||key==Qt::Key_Z||key==Qt::Key_Y||key==Qt::Key_Insert||key==Qt::Key_Left||key==Qt::Key_Right;
    return false;
}
CommandRegistry::CommandRegistry(QWidget*owner,StateProvider state,Prepare prepare):QObject(owner),owner_(owner),state_(std::move(state)),prepare_(std::move(prepare)){
    if(!owner||!state_)throw std::invalid_argument("Command registry requires window and state provider");
    qApp->installEventFilter(this);connect(qApp,&QApplication::focusChanged,this,[this](QWidget*,QWidget*){refresh();});connect(QApplication::clipboard(),&QClipboard::dataChanged,this,[this]{refresh();});
}
CommandRegistry::~CommandRegistry(){if(qApp)qApp->removeEventFilter(this);}
void CommandRegistry::bind(QAction*action,const CommandSpec&spec,std::function<void()>invoke,Enabled extra){
    if(!action||spec.id.isEmpty()||!invoke)throw std::invalid_argument("Invalid command binding");
    if(std::any_of(entries_.begin(),entries_.end(),[&](const Entry&e){return e.action==action;}))throw std::invalid_argument("Action already registered");
    action->setProperty("commandId",spec.id);action->setProperty("commandSource",spec.source);if(action->objectName().isEmpty())action->setObjectName("command."+spec.id);
    auto shipped=spec.windowsShortcut;
    if((spec.id=="layer.raise"||spec.id=="layer.lower")&&bracketKeysNeedAltGr())shipped=spec.id=="layer.raise"?"Ctrl+;":"Ctrl+,";
    if(!shipped.isEmpty())action->setShortcut(QKeySequence(shipped));
    if(spec.id=="edit.redo")action->setShortcuts({QKeySequence("Ctrl+Shift+Z"),QKeySequence("Ctrl+Y")});
    if(defaults_[spec.id].isEmpty())defaults_[spec.id]=action->shortcuts();
    if(!shortcuts_.count(spec.id)||shortcuts_[spec.id].isEmpty())shortcuts_[spec.id]=defaults_[spec.id];
    action->setShortcuts(shortcuts_[spec.id]);
    action->setShortcutContext(Qt::WindowShortcut);
    const auto index=entries_.size();entries_.push_back({action,spec,std::move(invoke),std::move(extra)});connect(action,&QAction::triggered,this,[this,index]{invokeEntry(index);});
    if(auto*menu=qobject_cast<QMenu*>(action->parent()))connect(menu,&QMenu::aboutToShow,this,[this]{refresh();});refresh();
}
void CommandRegistry::refresh(){
    if(refreshing_||!owner_)return;refreshing_=true;
    try{
        const auto state=state_();auto*text=textEditor(QApplication::focusWidget());
        for(const auto&e:entries_)if(e.action){
            bool enabled=commandEnabled(e.spec.gate,state)&&(!e.extra||e.extra(state));
            if(text&&e.spec.textCommand!=TextCommand::None){
                if(textEnabled(text,e.spec.textCommand))enabled=true;
                else if(!documentHistoryTextCommand(e.spec.textCommand))enabled=false;
            }
            e.action->setEnabled(enabled);
        }
    }
    catch(...){refreshing_=false;throw;}refreshing_=false;
}
bool CommandRegistry::invokeEntry(size_t index){
    if(index>=entries_.size()||!entries_[index].action)return false;auto entry=entries_[index];
    try{
    auto*text=textEditor(QApplication::focusWidget());
    if(text&&documentHistoryTextCommand(entry.spec.textCommand)&&!textEnabled(text,entry.spec.textCommand))text=nullptr;
    if(dispatchText(text,entry.spec.textCommand)){refresh();return true;}
    const auto state=state_();if(!commandEnabled(entry.spec.gate,state)||(entry.extra&&!entry.extra(state))){refresh();return false;}
    if(prepare_)prepare_(entry.spec.preparation,entry.spec.id);entry.invoke();refresh();return true;
    }catch(const std::exception&error){if(error_){error_(QString::fromUtf8(error.what()));return false;}throw;}
}
bool CommandRegistry::invoke(const QString&id){for(size_t i=0;i<entries_.size();++i)if(entries_[i].spec.id==id&&entries_[i].action)return invokeEntry(i);return false;}
std::vector<CommandListItem> CommandRegistry::listCommands()const{
    std::vector<CommandListItem> result;
    std::set<QString> seen;
    for(const auto&e:entries_){
        if(!e.action||!seen.insert(e.spec.id).second)continue;
        result.push_back({e.spec.id,e.spec.menu,hinted(normalized(e.spec.label),defaults_.at(e.spec.id),shortcuts_.at(e.spec.id)),displayShortcut(*e.action),e.action->isEnabled(),e.action->isChecked()});
    }
    return result;
}
QJsonArray CommandRegistry::manifest()const{QJsonArray result;for(const auto&e:entries_)if(e.action){QJsonArray shortcuts;for(const auto&key:e.action->shortcuts())shortcuts.append(key.toString(QKeySequence::PortableText));result.append(QJsonObject{{"id",e.spec.id},{"object_name",e.action->objectName()},{"menu",e.spec.menu},{"label",e.action->text()},{"shortcuts",shortcuts},{"class",int(e.spec.category)},{"gate",int(e.spec.gate)},{"preparation",int(e.spec.preparation)},{"text_command",int(e.spec.textCommand)},{"source",e.spec.source},{"enabled",e.action->isEnabled()}});}return result;}
bool CommandRegistry::eventFilter(QObject*object,QEvent*event){
    if(owner_&&event->type()==QEvent::ShortcutOverride){
        auto*widget=qobject_cast<QWidget*>(object);auto*focus=QApplication::focusWidget();
        auto*ke=static_cast<QKeyEvent*>(event);
        if(widget&&focus&&(focus==owner_||owner_->isAncestorOf(focus))&&isTextEditingWidget(focus)&&reservesTextShortcut(*ke)){
            auto*editor=textEditor(focus);auto command=shortcutTextCommand(*ke);
            if(command!=TextCommand::None&&editor&&!textEnabled(editor,command)){
                if(documentHistoryTextCommand(command)&&(widget==focus||widget==editor||widget==editor->parentWidget()))
                    invoke(command==TextCommand::Undo?"edit.undo":"edit.redo");
                event->accept();return true;
            }
            event->accept();return true;
        }
    }
    return QObject::eventFilter(object,event);
}
namespace {
QList<QKeySequence> unique(const QList<QKeySequence>& keys){QList<QKeySequence> result;for(const auto& key:keys)if(!key.isEmpty()&&!result.contains(key))result.push_back(key);return result;}
}
QString shortcutProblem(const QKeySequence& key){
    if(key.isEmpty())return "The shortcut is empty.";
    if(key.count()!=1)return portable(key)+" has more than one key combination; use a single combination.";
    const auto combination=key[0];const int code=combination.key();
    if(code==Qt::Key_unknown||code==Qt::Key_Control||code==Qt::Key_Shift||code==Qt::Key_Alt||code==Qt::Key_Meta||code==Qt::Key_AltGr)return "Add a key to the modifiers.";
    const auto mods=combination.keyboardModifiers()&~Qt::KeypadModifier;
    const bool plain=(mods&~Qt::ShiftModifier)==Qt::NoModifier;
    // Keys the canvas keeps for its own gestures: Escape, Tab, Enter, Space pan, digit opacity, bracket brush size, arrow nudges,
    // and Delete/Backspace with or without Alt/Ctrl/Shift (delete, fills). Shift+Delete stays assignable: it is Content-Aware Fill's shipped command key.
    const bool canvasKey=code==Qt::Key_Escape||code==Qt::Key_Tab||code==Qt::Key_Backtab||code==Qt::Key_Return||code==Qt::Key_Enter||code==Qt::Key_Space||(code>=Qt::Key_0&&code<=Qt::Key_9)||code==Qt::Key_BracketLeft||code==Qt::Key_BracketRight||code==Qt::Key_BraceLeft||code==Qt::Key_BraceRight||
        ((code==Qt::Key_Comma||code==Qt::Key_Semicolon||code==Qt::Key_Question||code==Qt::Key_Period)&&bracketKeysNeedAltGr());
    const bool arrow=code==Qt::Key_Left||code==Qt::Key_Right||code==Qt::Key_Up||code==Qt::Key_Down;
    if(arrow||(plain&&canvasKey)||((code==Qt::Key_Delete||code==Qt::Key_Backspace)&&!(code==Qt::Key_Delete&&mods==Qt::ShiftModifier)))return portable(key)+" is reserved for canvas editing.";
    return {};
}
std::vector<ShortcutConflict> findShortcutConflicts(const ShortcutMap& shortcuts){
    std::map<QString,ShortcutConflict> owners;
    for(const auto&[id,keys]:shortcuts)for(const auto& key:unique(keys)){auto& owner=owners[portable(key)];owner.key=key;owner.ids.push_back(id);}
    std::vector<ShortcutConflict> result;
    for(auto&[text,owner]:owners)if(owner.ids.size()>1)result.push_back(owner);
    return result;
}
bool CommandRegistry::applyShortcuts(const ShortcutMap& changes,QString* error){
    auto fail=[&](const QString& message){if(error)*error=message;return false;};
    auto merged=shortcuts_;
    for(const auto&[id,keys]:changes){
        if(!defaults_.count(id))return fail("Unknown command "+id+".");
        for(const auto& key:keys)if(const auto problem=shortcutProblem(key);!problem.isEmpty())return fail(problem);
        merged[id]=unique(keys);
    }
    if(const auto conflicts=findShortcutConflicts(merged);!conflicts.empty())return fail(portable(conflicts.front().key)+" is assigned to more than one command: "+conflicts.front().ids.join(", ")+".");
    shortcuts_=std::move(merged);
    for(const auto& e:entries_)if(e.action&&e.carriesShortcut)e.action->setShortcuts(shortcuts_[e.spec.id]);
    refreshShortcutHints();
    refresh();
    return true;
}
bool CommandRegistry::saveShortcuts(const ShortcutMap& changes,QSettings& settings,QString* error){
    const auto previous=shortcuts_;
    if(!applyShortcuts(changes,error))return false;
    std::map<QString,QVariant> stored;
    settings.beginGroup(shortcutSettingsGroup);for(const auto& key:settings.childKeys())stored[key]=settings.value(key);settings.endGroup();
    auto write=[&](const std::function<void()>& body){settings.remove(shortcutSettingsGroup);settings.beginGroup(shortcutSettingsGroup);body();settings.endGroup();settings.sync();return settings.status()==QSettings::NoError;};
    const bool saved=write([&]{for(const auto&[id,keys]:shortcuts_)if(keys!=defaults_[id]){QStringList text;for(const auto& key:keys)text.push_back(portable(key));settings.setValue(id,text.join('\t'));}});
    if(saved)return true;
    write([&]{for(const auto&[key,value]:stored)settings.setValue(key,value);});
    applyShortcuts(previous);
    if(error)*error="The shortcut settings could not be written. Your previous shortcuts are still active.";
    return false;
}
bool CommandRegistry::restoreShortcuts(QSettings& settings){
    ShortcutMap overrides;
    settings.beginGroup(shortcutSettingsGroup);
    for(const auto& id:settings.childKeys()){
        const auto value=settings.value(id);
        if(!defaults_.count(id)||value.typeId()!=QMetaType::QString)continue;
        QList<QKeySequence> keys;bool valid=true;
        for(const auto& text:value.toString().split('\t',Qt::SkipEmptyParts)){const auto key=QKeySequence::fromString(text,QKeySequence::PortableText);if(portable(key)!=text||!shortcutProblem(key).isEmpty()){valid=false;break;}keys.push_back(key);}
        if(valid)overrides[id]=keys;
    }
    settings.endGroup();
    // Drop only the overrides involved in a conflict so the remaining customizations survive.
    bool dropped=false;
    for(;;){
        auto merged=shortcuts_;for(const auto&[id,keys]:overrides)merged[id]=keys;
        bool removed=false;
        for(const auto& conflict:findShortcutConflicts(merged))for(const auto& id:conflict.ids)removed|=overrides.erase(id)>0;
        if(!removed)break;
        dropped=true;
    }
    return (overrides.empty()||applyShortcuts(overrides))&&!dropped;
}
void CommandRegistry::refreshShortcutHints(){
    struct Hint {QObject* object;const char* name;std::function<QString()> get;std::function<void(const QString&)> set;};
    for(const auto& e:entries_){
        if(!e.action)continue;
        auto* action=e.action.data();
        std::vector<Hint> hints{{action,"shortcutHintText",[action]{return action->text();},[action](const QString& text){action->setText(text);}},
            {action,"shortcutHintTip",[action]{return action->toolTip();},[action](const QString& text){action->setToolTip(text);}}};
        for(auto* object:action->associatedObjects())if(auto* widget=qobject_cast<QWidget*>(object)){
            hints.push_back({widget,"shortcutHintTip",[widget]{return widget->toolTip();},[widget](const QString& text){widget->setToolTip(text);}});
            hints.push_back({widget,"shortcutHintName",[widget]{return widget->accessibleName();},[widget](const QString& text){widget->setAccessibleName(text);}});
        }
        // Remember every shipped text before changing any of them: an action change also resyncs its tool buttons.
        for(const auto& hint:hints)if(!hint.object->property(hint.name).isValid())hint.object->setProperty(hint.name,hint.get());
        for(const auto& hint:hints){const auto text=hinted(hint.object->property(hint.name).toString(),defaults_[e.spec.id],shortcuts_[e.spec.id]);if(text!=hint.get())hint.set(text);}
    }
}
bool CommandRegistry::invokeShortcut(const QKeySequence& key){
    if(key.isEmpty())return false;
    for(bool carrying:{true,false})for(size_t i=0;i<entries_.size();++i){const auto& e=entries_[i];if(e.action&&e.carriesShortcut==carrying&&shortcuts_[e.spec.id].contains(key))return invokeEntry(i);}
    return false;
}
void CommandRegistry::releaseShortcut(QAction* action){
    if(!action)return;
    for(auto& e:entries_)if(e.action==action)e.carriesShortcut=false;
    action->setShortcuts({});
}
}
