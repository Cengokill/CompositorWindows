#define main rememberedSettingsBaseMain
#include "RememberedSettingsTests.cpp"
#undef main
#include "filters/CameraRaw.h"
#include "ui/ImportCommit.h"
#include "ui/LayerPanelWidgets.h"
#include "ui/LayerPanelTokens.h"
#include "ui/SegmentedControl.h"
#include <QScrollArea>
#include <QComboBox>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QImage>
#include <QLabel>
#include <QSlider>
#include <string>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QTest>
#include <QToolButton>
namespace {
void rawModal(Fixture& f, const std::function<void(QDialog&)>& configure, bool ok) {
    std::exception_ptr failure;
    bool visited = false, finished = false, submitted = false;
    QPointer<QDialog> panel;
    QMetaObject::Connection completion;
    QEventLoop wait;
    QTimer poll;
    poll.setInterval(5);
    QElapsedTimer elapsed;
    elapsed.start();
    QObject::connect(&poll, &QTimer::timeout, &f.window, [&] {
        try {
            if (elapsed.elapsed() > 15000) throw std::runtime_error("Camera Raw panel did not finish within 15 seconds");
            QDialog* dialog = panel ? panel.data() : nullptr;
            if (!dialog) for (auto* object : f.window.findChildren<QObject*>()) if (auto* session = dynamic_cast<ui::EditPanelSession*>(object))
                if (session->canvas() == f.window.canvas() && session->panel() && session->panel()->isVisible()) dialog = session->panel();
            if (!dialog) return;
            if (!visited) {
                visited = true;
                panel = dialog;
                completion = QObject::connect(dialog, &QDialog::finished, &wait, [&] { finished = true; wait.quit(); });
                configure(*dialog);
                if (!ok) { dialog->reject(); return; }
            }
            auto* box = dialog->findChild<QDialogButtonBox*>();
            auto* button = box ? box->button(QDialogButtonBox::Ok) : nullptr;
            if (!submitted && button && button->isEnabled()) { submitted = true; button->click(); }
        } catch (...) {
            failure = std::current_exception();
            poll.stop();
            if (panel) panel->reject();
            wait.quit();
        }
    });
    poll.start();
    f.trigger("filter.camera_raw");
    if (!finished && !failure) wait.exec();
    poll.stop();
    QObject::disconnect(completion);
    if (failure) std::rethrow_exception(failure);
    require(visited && finished, "Camera Raw panel opened and finished");
}
void identity_ok() {
    Fixture f;
    const auto before = f.a->document;
    rawModal(f, [](QDialog&) {}, true);
    require(f.a->document == before && f.a->history.undoCount() == 0, "OK on an identity grade adds no undo");
    require(f.a->toolState.filterSettings.cameraRaw.isIdentity(), "identity OK remembers the identity grade");
}
void commit_ok() {
    Fixture f;
    rawModal(f, [](QDialog& dialog) { field<QDoubleSpinBox>(dialog, "Exposure")->setValue(1); }, true);
    require(f.a->history.undoCount() == 1 && f.a->history.undoName() == "Camera Raw Filter", "OK adds one Camera Raw Filter undo");
    const auto pixel = f.a->document->layers.front().raster->pixel(0, 0);
    require(pixel.r > 165 && pixel.r < 190 && pixel.r == pixel.g && pixel.a == 255, "OK bakes about one stop");
    rawModal(f, [](QDialog& dialog) { require(field<QDoubleSpinBox>(dialog, "Exposure")->value() == 1, "reopen restores the committed exposure"); }, false);
}
void commit_auto_white_balance() {
    auto initial = document();
    const auto source = Raster::filled(initial.width, initial.height, {160, 110, 80, 255});
    initial.layers.front().raster = source;
    const auto balance = filters::CameraRawSettings::autoBalance(*source, {});
    require(balance && (balance->first != 0 || balance->second != 0), "fixture needs a white balance correction");
    Fixture f(initial);
    rawModal(f, [&](QDialog& dialog) {
        auto* choice = field<QComboBox>(dialog, "cameraRawWhiteBalance");
        auto* ok = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        choice->setCurrentIndex(1);
        require(!ok->isEnabled(), "selecting Auto disables OK until the result arrives");
        ok->click();
        require(dialog.isVisible() && f.a->history.undoCount() == 0, "immediate OK cannot apply stale white balance");
    }, true);
    const auto settings = f.a->toolState.filterSettings.cameraRaw;
    require(settings.whiteBalance == filters::CameraRawWhiteBalance::Auto &&
            settings.temperature == std::clamp(balance->first, -100., 100.) &&
            settings.tint == std::clamp(balance->second, -100., 100.),
            "OK uses the completed Auto white balance");
    const auto expected = filters::renderCameraRaw(*source, settings, {}, nullptr).raster;
    require(expected && f.a->history.undoCount() == 1 &&
            f.a->document->layers.front().raster->rgba() == expected->rgba(), "Auto correction commits one undoable edit");
}
void commit_during_native_preview() {
    Fixture f(document(2048, 1536));
    const auto before = f.a->document;
    f.a->toolState.filterSettings.cameraRaw.shadows = 35;
    std::exception_ptr failure;
    bool opened = false, finished = false, submitted = false;
    QPointer<QDialog> panel;
    QMetaObject::Connection completion;
    QEventLoop wait;
    QTimer poll;
    poll.setInterval(5);
    QElapsedTimer elapsed;
    elapsed.start();
    QObject::connect(&poll, &QTimer::timeout, &f.window, [&] {
        try {
            if (elapsed.elapsed() > 30000) throw std::runtime_error("Camera Raw native preview did not commit within 30 seconds");
            QDialog* dialog = panel ? panel.data() : nullptr;
            if (!dialog) for (auto* object : f.window.findChildren<QObject*>()) if (auto* session = dynamic_cast<ui::EditPanelSession*>(object))
                if (session->canvas() == f.window.canvas() && session->panel() && session->panel()->isVisible()) dialog = session->panel();
            if (!dialog) return;
            if (!opened) {
                opened = true;
                panel = dialog;
                completion = QObject::connect(dialog, &QDialog::finished, &wait, [&] { finished = true; wait.quit(); });
                field<QDoubleSpinBox>(*dialog, "Exposure")->setValue(1);
            }
            auto* box = dialog->findChild<QDialogButtonBox*>();
            auto* button = box ? box->button(QDialogButtonBox::Ok) : nullptr;
            auto* status = field<QLabel>(*dialog, "filterPreviewStatus");
            if (!submitted && button && button->isEnabled() && status->text() == "Updating preview…") {
                submitted = true;
                button->click();
            }
        } catch (...) {
            failure = std::current_exception();
            poll.stop();
            wait.quit();
        }
    });
    poll.start();
    f.trigger("filter.camera_raw");
    if (!finished && !failure) wait.exec();
    poll.stop();
    QObject::disconnect(completion);
    if (failure) std::rethrow_exception(failure);
    require(opened && submitted && finished, "OK was submitted during the native preview");
    require(f.a->history.undoCount() == 1 && f.a->history.undoName() == "Camera Raw Filter", "OK during a preview commits one Camera Raw Filter undo");
    const auto committed = f.a->document;
    auto rendered = filters::renderCameraRaw(*before->layers.front().raster, f.a->toolState.filterSettings.cameraRaw, {}, nullptr);
    require(f.a->toolState.filterSettings.cameraRaw.exposure == 1 &&
            committed->layers.front().raster->rgba() == rendered.raster->rgba(), "OK uses the latest settings at full resolution");
    f.trigger("edit.undo");
    require(f.a->document == before, "Undo restores the original raster after an in-flight OK");
    f.trigger("edit.redo");
    require(f.a->document == committed, "Redo restores the full native grade");
}
void native_preview_session() {
    constexpr int width = 3073, height = 64;
    auto initial = document(width, height);
    std::vector<Pixel> stripes(std::size_t(width) * height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const auto value = std::uint8_t(x % 2 == 0 ? 50 : 110);
        stripes[std::size_t(y) * width + x] = {value, value, value, 255};
    }
    const auto source = Raster::fromRgba(width, height, reinterpret_cast<const std::uint8_t*>(stripes.data()), std::size_t(width) * 4);
    initial.layers.front().raster = source;
    Fixture f(initial);
    auto waitFor = [](const auto& condition, const char* failure) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (!condition() && elapsed.elapsed() < 15000) QTest::qWait(5);
        require(condition(), failure);
    };
    f.trigger("filter.camera_raw");
    QPointer<ui::EditPanelSession> session;
    for (auto* object : f.window.findChildren<QObject*>()) {
        auto* candidate = dynamic_cast<ui::EditPanelSession*>(object);
        if (candidate && candidate->panel() && candidate->panel()->isVisible() && candidate->canvas() == f.window.canvas()) session = candidate;
    }
    require(bool(session), "Camera Raw command opened its edit session");
    auto* exposure = field<QDoubleSpinBox>(*session->panel(), "Exposure");
    auto* enabled = field<QCheckBox>(*session->panel(), "filterPreviewEnabled");
    auto* status = field<QLabel>(*session->panel(), "filterPreviewStatus");
    const auto previewRaster = [&]() -> std::shared_ptr<const Raster> {
        const auto preview = session->previewDocument();
        return preview ? preview->layers.front().raster : nullptr;
    };
    for (const double value : {.5, -.5, 1.}) exposure->setValue(value);
    filters::CameraRawSettings expected;
    expected.exposure = 1;
    const auto latest = filters::renderCameraRaw(*source, expected, {}, nullptr).raster;
    waitFor([&] {
        const auto shown = previewRaster();
        return shown && shown->width == width && shown->pixel(3010, 10) == latest->pixel(3010, 10);
    }, "preview converges to the latest slider value at native dimensions");
    require(previewRaster()->rgba() == latest->rgba(), "native preview retains the one-pixel stripes and full grade");
    exposure->setValue(-1);
    enabled->setChecked(false);
    waitFor([&] { return status->text() == "Preview"; }, "hidden preview work settled");
    require(!previewRaster() && !f.a->effectPreview, "Preview off keeps late results off the canvas");
    exposure->setValue(2);
    waitFor([&] { return !previewRaster() && !f.a->effectPreview && status->text() == "Preview"; },
            "Preview off keeps later Exposure moves off the canvas");
    enabled->setChecked(true);
    require(!previewRaster() && !f.a->effectPreview, "Preview on waits for the worker to prepare a viewport");
    auto* canvas = f.window.canvas();
    const auto oldBounds = canvas->viewportBounds();
    canvas->zoomAt(1.5, QPointF(80, 60));
    canvas->panBy(QPointF(12.5, 0));
    require(canvas->viewportBounds() != oldBounds && canvas->deferViewportComposite && canvas->deferViewportComposite(),
            "changed bounds defer composition while the Camera Raw worker is active");
    expected.exposure = 2;
    const auto bright = filters::renderCameraRaw(*source, expected, {}, nullptr).raster;
    waitFor([&] { return previewRaster() && previewRaster()->rgba() == bright->rgba(); },
            "Preview on displays the latest completed grade after preparing the new viewport");
    exposure->setValue(.7);
    session->cancel();
    waitFor([&] { return session.isNull(); }, "cancelled panel retired");
    require(!canvas->deferViewportComposite && !canvas->deferNavigatorComposite &&
            !f.a->effectPreview && f.a->document == initial && f.a->history.undoCount() == 0,
            "Cancel leaves the document, history and canvas unchanged");
}
void cancel_keeps() {
    Fixture f;
    const auto before = f.a->document;
    rawModal(f, [](QDialog& dialog) { field<QDoubleSpinBox>(dialog, "Exposure")->setValue(1); field<QDoubleSpinBox>(dialog, "Shadows")->setValue(100); }, false);
    require(f.a->document == before && f.a->history.undoCount() == 0 && f.a->toolState.filterSettings.cameraRaw.exposure == 0 && f.a->toolState.filterSettings.cameraRaw.shadows == 0, "Cancel does not remember or change pixels");
}
void texture_grading_session() {
    auto initial = document(256, 64);
    std::vector<Pixel> pixels(256 * 64);
    for (int y = 0; y < 64; ++y) for (int x = 0; x < 256; ++x) {
        const auto value = std::uint8_t(std::clamp(x + (y % 2 ? 20 : -20), 0, 255));
        pixels[std::size_t(y) * 256 + x] = {value, value, value, 255};
    }
    const auto source = Raster::fromRgba(256, 64, reinterpret_cast<const std::uint8_t*>(pixels.data()), 256 * 4);
    initial.layers.front().raster = source;
    Fixture f(initial);
    f.a->toolState.filterSettings.cameraRaw.grading.shadows = {30, 80, 0};
    f.trigger("filter.camera_raw");
    QPointer<ui::EditPanelSession> session;
    for (auto* object : f.window.findChildren<QObject*>()) {
        auto* candidate = dynamic_cast<ui::EditPanelSession*>(object);
        if (candidate && candidate->panel() && candidate->panel()->isVisible() && candidate->canvas() == f.window.canvas()) session = candidate;
    }
    require(bool(session), "Camera Raw session opened");
    auto* panel = session->panel();
    field<QDoubleSpinBox>(*panel, "Texture")->setValue(-100);
    field<QDoubleSpinBox>(*panel, "Texture")->setValue(100);
    field<QDoubleSpinBox>(*panel, "Blending")->setValue(100);
    field<QDoubleSpinBox>(*panel, "Balance")->setValue(-100);
    auto settings = f.a->toolState.filterSettings.cameraRaw;
    settings.texture = 100; settings.grading.blending = 100; settings.grading.balance = -100;
    const auto expected = filters::renderCameraRaw(*source, settings, {}, nullptr).raster;
    QElapsedTimer elapsed; elapsed.start();
    while (elapsed.elapsed() < 15000) {
        auto preview = session->previewDocument();
        if (preview && preview->layers.front().raster->rgba() == expected->rgba()) break;
        QTest::qWait(5);
    }
    require(session->previewDocument() && session->previewDocument()->layers.front().raster->rgba() == expected->rgba(), "preview converges to texture and grading settings");
    panel->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
    elapsed.restart();
    while (session && elapsed.elapsed() < 15000) QTest::qWait(5);
    require(!session && f.a->history.undoCount() == 1, "OK closes and creates one undo");
    const auto committed = f.a->document;
    require(committed->layers.front().raster->rgba() == expected->rgba(), "OK commits the preview pixels");
    f.trigger("edit.undo"); require(f.a->document == initial, "Undo restores original pixels");
    f.trigger("edit.redo"); require(f.a->document == committed, "Redo restores the grade");
}
void raw_import_history() {
    Fixture f;
    f.a->history.byteLimit=0;
    const auto original=f.a->document;
    ui::ImportResult result;result.before={f.a->document,f.a->active};result.after=result.before;
    Layer layer=result.after.document->layers.front();layer.id=newId();
    auto deep=makeDeep(40,20,DeepImage::Format::Unorm16);
    for(size_t i=0;i<deep->samples.size();i+=4){deep->samples[i]=deep->samples[i+1]=deep->samples[i+2]=128*257;deep->samples[i+3]=65535;}
    layer.deep=std::move(deep);
    result.after.document->layers.push_back(layer);result.after.active=layer.id;
    result.imported=1;result.importedDeepRaw=true;
    ui::commitPreparedImport(*f.a,result);f.select(f.b);f.select(f.a);
    const auto imported=f.a->document;
    rawModal(f, [](QDialog&) {}, false);
    f.trigger("edit.undo");require(f.a->document==original,"undo did not remove RAW import");
    f.trigger("edit.redo");require(f.a->document==imported,"redo did not restore RAW import");
    rawModal(f, [](QDialog& dialog) { field<QDoubleSpinBox>(dialog,"Exposure")->setValue(1); field<QDoubleSpinBox>(dialog,"Shadows")->setValue(100); }, true);
    const auto filtered=f.a->document;
    require(filtered!=imported&&f.a->history.undoCount()==2,"RAW filter did not create a separate history entry");
    require(filtered->layers.back().deep && filtered->layers.back().deep->format == DeepImage::Format::Unorm16, "adaptive shadows must retain the imported RAW layer's 16-bit samples");
    f.trigger("edit.undo");require(f.a->document==imported,"first undo did not remove the filter");
    f.trigger("edit.undo");require(f.a->document==original,"second undo did not remove the import");
    f.trigger("edit.redo");require(f.a->document==imported,"redo did not restore the import");
    f.trigger("edit.redo");require(f.a->document==filtered,"redo did not restore the filter");
}
void hidden_group() {
    Fixture f;
    const auto before = f.a->document;
    rawModal(f, [](QDialog& dialog) {
        field<QDoubleSpinBox>(dialog, "Exposure")->setValue(1);
        field<QToolButton>(dialog, "eye.light")->setChecked(false);
    }, true);
    require(f.a->document == before && f.a->history.undoCount() == 0 && f.a->toolState.filterSettings.cameraRaw.exposure == 0, "OK with the Light eye off and exposure 1 adds no undo");
    rawModal(f, [](QDialog& dialog) {
        field<QDoubleSpinBox>(dialog, "Exposure")->setValue(1);
        field<QDoubleSpinBox>(dialog, "Temperature")->setValue(40);
        field<QToolButton>(dialog, "eye.light")->setChecked(false);
    }, true);
    require(f.a->history.undoCount() == 1 && f.a->toolState.filterSettings.cameraRaw.exposure == 0 && f.a->toolState.filterSettings.cameraRaw.temperature == 40, "a hidden Light group is omitted from the remembered grade");
    const auto pixel = f.a->document->layers.front().raster->pixel(0, 0);
    require(pixel.r != pixel.b, "the committed grade keeps temperature");
    rawModal(f, [](QDialog& dialog) {
        require(field<QDoubleSpinBox>(dialog, "Exposure")->value() == 0 && field<QDoubleSpinBox>(dialog, "Temperature")->value() == 40, "reopen shows the rendered grade");
    }, false);
}
void dock_and_menu() {
    Fixture f;
    QStringList labels;
    for (auto* menu : f.window.findChildren<QMenu*>()) if (menu->title() == "&Filters") for (auto* action : menu->actions()) labels << action->text();
    require(labels.indexOf("Lens Correction…") + 1 == labels.indexOf("Camera Raw Filter…"), "Camera Raw Filter follows Lens Correction");
    f.window.show();
    f.window.setGeometry(80, 60, 1000, 700);
    QApplication::processEvents();
    QPointer<QDialog> panel;
    QEventLoop wait;
    QTimer::singleShot(0, &f.window, [&] { f.trigger("filter.camera_raw"); });
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, &f.window, [&] {
        for (auto* object : f.window.findChildren<QObject*>()) if (auto* session = dynamic_cast<ui::EditPanelSession*>(object))
            if (session->panel() && session->panel()->isVisible()) { panel = session->panel(); wait.quit(); }
    });
    poll.start();
    QTimer::singleShot(15000, &wait, &QEventLoop::quit);
    wait.exec();
    poll.stop();
    require(panel, "docked panel opened");
    auto matches = [&] {
        const auto frame = f.window.frameGeometry();
        const auto box = panel->frameGeometry();
        if (panel->width() == 440 && box.height() == frame.height() && box.right() == frame.right() && box.top() == frame.top()) return true;
        throw std::runtime_error("dock panel " + std::to_string(box.x()) + "," + std::to_string(box.y()) + " " + std::to_string(box.width()) + "x" + std::to_string(box.height()) + " frame " + std::to_string(frame.x()) + "," + std::to_string(frame.y()) + " " + std::to_string(frame.width()) + "x" + std::to_string(frame.height()));
    };
    QApplication::processEvents();
    require(matches(), "the panel docks to the window's right edge and height");
    f.window.setGeometry(140, 100, 1100, 760);
    QApplication::processEvents();
    require(matches(), "the dock follows move and resize");
    panel->reject();
    QApplication::processEvents();
}
QPointF brightCentroid(const QImage& image) {
    double weight = 0, sumX = 0, sumY = 0;
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) {
        const QColor color = image.pixelColor(x, y);
        if (color.alpha() < 170 || color.red() < 210 || color.green() < 210 || color.blue() < 210) continue;
        weight += 1;
        sumX += x + 0.5;
        sumY += y + 0.5;
    }
    if (weight < 20) throw std::runtime_error("control mark is not visible");
    return {sumX / weight, sumY / weight};
}
void slider_knob_geometry() {
    Fixture f;
    rawModal(f, [](QDialog& dialog) {
        QApplication::sendPostedEvents();
        auto* exposure = field<QDoubleSpinBox>(dialog, "Exposure");
        require(exposure->text() == exposure->locale().toString(0.0, 'f', 2), "exposure value is shown");
        require(exposure->width() >= exposure->fontMetrics().horizontalAdvance(exposure->text()) + 8, "exposure value fits in its field");
        auto* slider = field<QSlider>(dialog, "Exposure slider");
        QImage sliderImage(slider->size(), QImage::Format_ARGB32_Premultiplied);
        sliderImage.fill(Qt::transparent);
        slider->render(&sliderImage);
        const QPointF knob = brightCentroid(sliderImage);
        require(std::abs(knob.y() - sliderImage.height() / 2.0) <= 1.25, "slider knob is vertically centered");
        require(std::abs(knob.x() - sliderImage.width() / 2.0) <= 2.0, "slider knob starts centered on the track");
        slider->setValue(slider->maximum());
        sliderImage.fill(Qt::transparent);
        slider->render(&sliderImage);
        int lists = 0;
        for (auto* box : dialog.findChildren<QComboBox*>()) { ++lists; require(dynamic_cast<compositor::ui::CapsuleDropdown*>(box) && box->property("glassPopup").toBool(), "Camera Raw lists use the glass drop-down"); }
        require(lists >= 8, "Camera Raw lists were found");
        require(sliderImage.pixelColor(sliderImage.width() / 4, sliderImage.height() / 2).name() == "#067dff", "reached track is the application blue");
        require(sliderImage.pixelColor(sliderImage.width() - 9, sliderImage.height() / 2).name() == "#e0e0e0", "knob is the shared option-slider knob");
        bool luminanceFits = false;
        for (auto* label : dialog.findChildren<QLabel*>()) {
            if (label->text() != "Luminance" || !label->isVisible()) continue;
            luminanceFits = label->width() >= label->fontMetrics().horizontalAdvance(label->text());
            break;
        }
        require(luminanceFits, "color grading luminance text is not truncated");
        auto* wheel = dialog.findChild<QWidget*>("cameraRawGradeShadows");
        require(wheel && wheel->isVisible(), "shadows grade wheel is visible");
        const QPointF edge(wheel->width() - 12, wheel->height() / 2.0);
        const QPointF global = wheel->mapToGlobal(edge);
        QMouseEvent press(QEvent::MouseButtonPress, edge, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(wheel, &press);
        QImage wheelImage(wheel->size(), QImage::Format_ARGB32_Premultiplied);
        wheelImage.fill(Qt::transparent);
        wheel->render(&wheelImage);
        const QPointF point = brightCentroid(wheelImage);
        require(point.x() > wheel->width() * 0.62, "color grading point follows the pointer");
        QMouseEvent release(QEvent::MouseButtonRelease, edge, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(wheel, &release);
    }, false);
}
int pixelsOf(QWidget& widget, const char* color) {
    const auto image = widget.grab().toImage();
    int found = 0;
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) found += image.pixelColor(x, y).name() == color;
    return found;
}
void modern_style() {
    namespace tokens = compositor::ui::layer_panel;
    Fixture f;
    f.window.show();
    rawModal(f, [](QDialog& dialog) {
        QApplication::processEvents();
        auto* panel = dialog.findChild<QWidget*>("cameraRawPanel");
        require(panel, "Camera Raw content");
        for (const char* title : {"Curve", "Effects", "Detail", "Optics", "Geometry", "Calibration"}) {
            auto* section = field<QToolButton>(dialog, ("section." + std::string(title)).c_str());
            if (!section->isChecked()) section->click();
        }
        QApplication::processEvents();
        const QStringList families{"Reds", "Oranges", "Yellows", "Greens", "Aquas", "Blues", "Purples", "Magentas"};
        int swatches = 0;
        for (auto* button : panel->findChildren<QAbstractButton*>()) {
            if (qobject_cast<QCheckBox*>(button) || button->property("dialogPill").toBool() || button->property("segment").toBool()) continue;
            if (button->objectName().startsWith("section.") || button->objectName().startsWith("eye.")) continue;
            require(button->isCheckable() && button->styleSheet().contains("border-radius: 14px"), "a Camera Raw button keeps the old style");
            require(button->size() == QSize(28, 28), "a mixer family swatch is round");
            ++swatches;
        }
        require(swatches == 8, "eight mixer family swatches");
        auto* box = dialog.findChild<QDialogButtonBox*>();
        require(box->button(QDialogButtonBox::Ok)->property("dialogPill").toBool() && box->button(QDialogButtonBox::Ok)->property("primary").toBool(), "OK is the primary capsule");
        require(box->button(QDialogButtonBox::Cancel)->property("dialogPill").toBool() && !box->button(QDialogButtonBox::Cancel)->property("primary").toBool(), "Cancel is a quiet capsule");
        const auto surface = dialog.grab().toImage();
        require(surface.pixelColor(4, surface.height() / 2).name() == tokens::background, "the panel uses the neutral surface");
        require(field<QLabel>(dialog, "filterPreviewStatus")->styleSheet().contains(tokens::secondary), "the status line uses the neutral secondary text");
        auto* scroll = panel->findChild<QScrollArea*>();
        require(scroll && scroll->widget()->minimumSizeHint().width() <= scroll->viewport()->width(), "every section fits the panel width");

        auto* curveMode = compositor::ui::findSegmentedControl(&dialog, "cameraRawCurveMode");
        auto* channel = field<QComboBox>(dialog, "cameraRawCurveChannel");
        require(curveMode && curveMode->currentIndex() == 0 && !channel->isVisible(), "the parametric curve starts chosen");
        curveMode->segment(1)->click();
        require(channel->isVisible(), "Point shows the curve channel");
        curveMode->segment(0)->click();
        require(!channel->isVisible(), "Parametric hides the curve channel");
        auto* page = compositor::ui::findSegmentedControl(&dialog, "cameraRawMixerPage");
        auto* tab = compositor::ui::findSegmentedControl(&dialog, "cameraRawMixerTab");
        require(page && tab && page->currentIndex() == 1 && !tab->isVisible(), "the Color page starts chosen");
        page->segment(0)->click();
        auto* redSaturation = field<QDoubleSpinBox>(dialog, "Reds Saturation");
        require(tab->isVisible() && !redSaturation->isVisible(), "HSL starts on Hue");
        tab->segment(1)->click();
        require(redSaturation->isVisible(), "the Saturation tab shows its rows");
        page->segment(2)->click();
        require(!tab->isVisible() && !redSaturation->isVisible() && field<QCheckBox>(dialog, "cameraRawVisualize")->isVisible(), "Point shows its own page");
        page->segment(1)->click();

        auto* reds = field<QToolButton>(dialog, "Reds");
        auto* blues = field<QToolButton>(dialog, "Blues");
        require(pixelsOf(*reds, tokens::primary) > 20 && pixelsOf(*blues, tokens::primary) == 0, "only the chosen family is ringed");
        blues->click();
        require(pixelsOf(*blues, tokens::primary) > 20 && pixelsOf(*reds, tokens::primary) == 0, "the ring follows the chosen family");

        auto* clip = field<QToolButton>(dialog, "clipHighlights");
        require(pixelsOf(*clip, "#067dff") == 0, "an off clipping button is quiet");
        clip->click();
        require(pixelsOf(*clip, "#067dff") > 50, "an on clipping button fills with the accent blue");
        auto* target = field<QToolButton>(dialog, "Curve Target");
        target->click();
        require(target->isChecked() && pixelsOf(*target, "#067dff") > 100, "an armed tool fills with the accent blue");
        target->click();
        require(!target->isChecked() && pixelsOf(*target, "#067dff") == 0, "a disarmed tool is quiet again");
    }, false);
}
int changedPixels(const QImage& before, const QImage& after) {
    int found = 0;
    for (int y = 0; y < before.height(); ++y) for (int x = 0; x < before.width(); ++x) found += before.pixel(x, y) != after.pixel(x, y);
    return found;
}
// Pixels of the area that change when the widget takes the keyboard focus.
int focusRing(QDialog& dialog, QWidget& widget, QWidget& area) {
    dialog.activateWindow();
    require(QTest::qWaitForWindowActive(&dialog, 3000), "Camera Raw window is active");
    if (auto* focused = QApplication::focusWidget()) focused->clearFocus();
    QTest::qWait(200);
    require(!widget.hasFocus(), "the control starts without the keyboard focus");
    const auto before = area.grab().toImage();
    widget.setFocus(Qt::TabFocusReason);
    QTest::qWait(200);
    require(widget.hasFocus(), "the control takes the keyboard focus");
    return changedPixels(before, area.grab().toImage());
}
void keyboard_choices() {
    Fixture f;
    f.window.show();
    rawModal(f, [](QDialog& dialog) {
        dialog.activateWindow();
        require(QTest::qWaitForWindowActive(&dialog, 3000), "Camera Raw window is active");
        for (const char* title : {"Curve"}) {
            auto* section = field<QToolButton>(dialog, ("section." + std::string(title)).c_str());
            if (!section->isChecked()) section->click();
        }
        field<QDoubleSpinBox>(dialog, "Exposure")->setValue(1);
        auto* ok = dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
        require(QTest::qWaitFor([ok] { return ok->isEnabled(); }, 5000), "OK is ready");
        auto* mode = compositor::ui::findSegmentedControl(&dialog, "cameraRawCurveMode");
        auto* channel = field<QComboBox>(dialog, "cameraRawCurveChannel");
        require(focusRing(dialog, *mode->segment(1), *mode) > 20, "an unchosen segment shows the keyboard focus");
        require(focusRing(dialog, *mode->segment(0), *mode) > 20, "the chosen segment shows the keyboard focus");
        auto* reds = field<QToolButton>(dialog, "Reds");
        auto* blues = field<QToolButton>(dialog, "Blues");
        require(reds->isChecked() && focusRing(dialog, *blues, *blues) > 20, "an unchosen swatch shows the keyboard focus");
        require(focusRing(dialog, *reds, *reds) > 20, "the chosen swatch shows the keyboard focus");
        require(pixelsOf(*reds, compositor::ui::layer_panel::primary) > 20 && pixelsOf(*reds, compositor::ui::layer_panel::accent) > 20, "a focused chosen swatch keeps its ring and adds the accent blue");
        for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
            const int next = key == Qt::Key_Return ? 1 : 0;
            mode->segment(next)->setFocus(Qt::TabFocusReason);
            QTest::keyClick(mode->segment(next), key);
            QTest::qWait(200);
            require(mode->currentIndex() == next && channel->isVisible() == (next == 1), "Enter chooses the focused segment");
            require(dialog.isVisible() && ok->isEnabled(), "Enter on a segment leaves the panel open");
        }
        // A set of exclusive choices is one Tab stop; the arrow keys move through it.
        auto* greens = field<QToolButton>(dialog, "Greens");
        auto* aquas = field<QToolButton>(dialog, "Aquas");
        auto* hue = field<QSlider>(dialog, "Hue slider");
        auto press = [](Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
            require(QApplication::focusWidget(), "a control has the keyboard focus");
            QTest::keyClick(QApplication::focusWidget(), key, modifiers);
        };
        QTest::mouseClick(greens, Qt::LeftButton);
        require(greens->isChecked() && greens->hasFocus(), "a clicked swatch takes the focus");
        press(Qt::Key_Tab);
        require(hue->hasFocus(), "Tab goes on from the clicked swatch to the first slider below");
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        require(greens->hasFocus(), "Shift+Tab comes back to the chosen swatch");
        press(Qt::Key_Right);
        require(aquas->isChecked() && aquas->hasFocus(), "Right chooses the next swatch");
        press(Qt::Key_Left);
        require(greens->isChecked() && greens->hasFocus(), "Left chooses the previous swatch");
    }, false);
    require(f.a->history.undoCount() == 0, "Enter on a segment commits nothing");
}
Document checkerboard() {
    auto picture = document(96, 64);
    std::vector<Pixel> pixels(std::size_t(picture.width) * picture.height);
    for (int y = 0; y < picture.height; ++y) for (int x = 0; x < picture.width; ++x)
        pixels[std::size_t(y) * picture.width + x] = ((x / 8) + (y / 8)) % 2 ? Pixel{240, 240, 240, 255} : Pixel{20, 20, 20, 255};
    picture.layers[0].raster = Raster::fromRgba(picture.width, picture.height, reinterpret_cast<const uint8_t*>(pixels.data()), std::size_t(picture.width) * 4);
    return picture;
}
void saveShot(const QImage& image, const char* name) {
    const char* dir = std::getenv("COMPOSITOR_GUIDE_SHOTS");
    if (!dir || !*dir) return;
    QDir().mkpath(QString::fromLocal8Bit(dir));
    require(image.save(QString::fromLocal8Bit(dir) + QLatin1Char('/') + QLatin1String(name)), "guide screenshot save failed");
}
bool guideInk(QColor color) { return color.red() >= 250 && color.green() >= 250 && color.blue() >= 250; }
QColor sampleDocument(const QImage& image, NativeCanvas& canvas, Point document) {
    const auto view = canvas.viewMapping().toView(document);
    const double scale = canvas.devicePixelRatioF();
    const int x = std::clamp(int(std::lround(view.x * scale)), 0, image.width() - 1);
    const int y = std::clamp(int(std::lround(view.y * scale)), 0, image.height() - 1);
    return image.pixelColor(x, y);
}
QImage captureCanvas(NativeCanvas& canvas) {
    QApplication::processEvents();
    auto image = canvas.captureRendered();
    require(!image.isNull() && canvas.deviceReady() && canvas.deviceError().isEmpty(), "canvas capture unavailable");
    return image;
}
void sendPointer(NativeCanvas& canvas, QEvent::Type type, Point view, Qt::MouseButton button, Qt::MouseButtons buttons) {
    const QPointF local(view.x, view.y);
    require(local.x() >= 1 && local.y() >= 1 && local.x() < canvas.width() - 1 && local.y() < canvas.height() - 1, "guide pointer is outside the canvas");
    QMouseEvent event(type, local, canvas.mapToGlobal(local), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &event);
}
Point viewPoint(NativeCanvas& canvas, Point document) {
    const auto view = canvas.viewMapping().toView(document);
    return {view.x, view.y};
}
void armGuides(QDialog& dialog) {
    auto* geometry = field<QToolButton>(dialog, "Geometry");
    if (!geometry->isChecked()) geometry->click();
    auto* draw = field<QToolButton>(dialog, "Draw Guides");
    require(!draw->isChecked(), "Draw Guides was already armed");
    draw->click();
    require(draw->isChecked(), "Draw Guides did not arm");
}
filters::CameraRawGeometryGuide guideFromDocument(const Transform& transform, Point start, Point end) {
    auto axis = [&](Point point) {
        const auto unit = transform.toUnit(point);
        return std::pair{std::clamp(unit.x, 0., 1.), std::clamp(1. - unit.y, 0., 1.)};
    };
    const auto a = axis(start), b = axis(end);
    return {a.first, a.second, b.first, b.second};
}
bool sameRaster(const Raster& left, const Raster& right) {
    if (left.width != right.width || left.height != right.height) return false;
    for (int y = 0; y < left.height; ++y) for (int x = 0; x < left.width; ++x) if (left.pixel(x, y) != right.pixel(x, y)) return false;
    return true;
}
bool differentRaster(const Raster& left, const Raster& right) { return !sameRaster(left, right); }
QDialog* openCameraRaw(Fixture& f) {
    QPointer<QDialog> panel;
    QEventLoop wait;
    QTimer poll;
    poll.setInterval(5);
    QElapsedTimer elapsed;
    elapsed.start();
    QObject::connect(&poll, &QTimer::timeout, &f.window, [&] {
        if (elapsed.elapsed() > 15000) { wait.quit(); return; }
        for (auto* object : f.window.findChildren<QObject*>()) if (auto* session = dynamic_cast<ui::EditPanelSession*>(object))
            if (session->canvas() == f.window.canvas() && session->panel() && session->panel()->isVisible()) { panel = session->panel(); wait.quit(); }
    });
    poll.start();
    f.trigger("filter.camera_raw");
    wait.exec();
    poll.stop();
    require(panel, "Camera Raw panel opened");
    return panel.data();
}
void guided_lines() {
    Fixture f(checkerboard());
    const auto untouched = f.a->document;
    const Point start{30, 20}, end{66, 44};
    const Point flippedStart{start.x, end.y};
    f.window.show();
    f.window.setGeometry(40, 40, 1200, 820);
    QApplication::processEvents();
    auto* canvas = f.window.canvas();
    require(canvas && canvas->width() > 200 && canvas->height() > 200, "canvas has a layout size");
    canvas->fit();
    QApplication::processEvents();
    auto* dialog = openCameraRaw(f);
    armGuides(*dialog);
    sendPointer(*canvas, QEvent::MouseButtonPress, viewPoint(*canvas, start), Qt::LeftButton, Qt::LeftButton);
    sendPointer(*canvas, QEvent::MouseMove, viewPoint(*canvas, end), Qt::NoButton, Qt::LeftButton);
    const auto during = captureCanvas(*canvas);
    saveShot(during, "during.png");
    require(guideInk(sampleDocument(during, *canvas, end)), "in-progress guide is not visible at the pointer");
    require(!guideInk(sampleDocument(during, *canvas, flippedStart)), "in-progress guide uses the stored Y axis instead of the pointer");
    sendPointer(*canvas, QEvent::MouseButtonRelease, viewPoint(*canvas, end), Qt::LeftButton, Qt::NoButton);
    const auto accepted = captureCanvas(*canvas);
    saveShot(accepted, "accepted.png");
    require(guideInk(sampleDocument(accepted, *canvas, start)) && guideInk(sampleDocument(accepted, *canvas, end)), "accepted guide is not visible");
    const auto anchor = viewPoint(*canvas, Point{(start.x + end.x) / 2, (start.y + end.y) / 2});
    canvas->zoomAt(canvas->zoom * 2, QPointF(anchor.x, anchor.y));
    canvas->panBy({28, -18});
    QApplication::processEvents();
    const auto zoomed = captureCanvas(*canvas);
    saveShot(zoomed, "zoomed.png");
    require(guideInk(sampleDocument(zoomed, *canvas, start)) && guideInk(sampleDocument(zoomed, *canvas, end)), "guide left the image after zoom and pan");
    require(!guideInk(sampleDocument(zoomed, *canvas, flippedStart)), "zoomed guide follows the flipped axis");
    field<QPushButton>(*dialog, "Clear Guides")->click();
    QApplication::processEvents();
    const auto cleared = captureCanvas(*canvas);
    saveShot(cleared, "cleared.png");
    require(!guideInk(sampleDocument(cleared, *canvas, start)) && !guideInk(sampleDocument(cleared, *canvas, end)), "Clear Guides left the guide visible");
    armGuides(*dialog);
    sendPointer(*canvas, QEvent::MouseButtonPress, viewPoint(*canvas, start), Qt::LeftButton, Qt::LeftButton);
    sendPointer(*canvas, QEvent::MouseMove, viewPoint(*canvas, end), Qt::NoButton, Qt::LeftButton);
    sendPointer(*canvas, QEvent::MouseButtonRelease, viewPoint(*canvas, end), Qt::LeftButton, Qt::NoButton);
    require(guideInk(sampleDocument(captureCanvas(*canvas), *canvas, end)), "second guide is not visible");
    dialog->reject();
    QApplication::processEvents();
    const auto cancelled = captureCanvas(*canvas);
    saveShot(cancelled, "cancelled.png");
    require(!guideInk(sampleDocument(cancelled, *canvas, start)) && !guideInk(sampleDocument(cancelled, *canvas, end)), "Cancel left the guide visible");
    require(f.a->document == untouched && f.a->history.undoCount() == 0, "Cancel changed the document");
    const auto source = f.a->document->layers.front().raster;
    const auto transform = f.a->document->layers.front().transform;
    filters::CameraRawGeometryGuide viewed{};
    rawModal(f, [&](QDialog& panel) {
        canvas->fit();
        const auto center = viewPoint(*canvas, Point{(start.x + end.x) / 2, (start.y + end.y) / 2});
        canvas->zoomAt(canvas->zoom * 2, QPointF(center.x, center.y));
        canvas->panBy({36, -12});
        QApplication::processEvents();
        const auto viewStart = viewPoint(*canvas, start), viewEnd = viewPoint(*canvas, end);
        viewed = guideFromDocument(transform, Point{viewStart.x, viewStart.y}, Point{viewEnd.x, viewEnd.y});
        armGuides(panel);
        sendPointer(*canvas, QEvent::MouseButtonPress, viewStart, Qt::LeftButton, Qt::LeftButton);
        sendPointer(*canvas, QEvent::MouseMove, viewEnd, Qt::NoButton, Qt::LeftButton);
        sendPointer(*canvas, QEvent::MouseButtonRelease, viewEnd, Qt::LeftButton, Qt::NoButton);
        const auto committedView = captureCanvas(*canvas);
        saveShot(committedView, "after.png");
        require(guideInk(sampleDocument(committedView, *canvas, start)), "guide is not visible while zoomed before OK");
    }, true);
    require(f.a->history.undoCount() == 1 && f.a->history.undoName() == "Camera Raw Filter", "OK did not commit the guided grade");
    const auto baked = f.a->document->layers.front().raster;
    const auto& remembered = f.a->toolState.filterSettings.cameraRaw;
    const auto expected = guideFromDocument(transform, start, end);
    require(remembered.geometry.upright == filters::CameraRawUpright::Guided && remembered.geometry.guides.size() == 1, "OK did not remember one guided line");
    const auto& guide = remembered.geometry.guides.front();
    require(std::abs(guide.startX - expected.startX) < 1e-4 && std::abs(guide.startY - expected.startY) < 1e-4 && std::abs(guide.endX - expected.endX) < 1e-4 && std::abs(guide.endY - expected.endY) < 1e-4, "remembered guide is not the layer-unit line");
    require(std::abs(guide.startX - viewed.startX) > 0.05 || std::abs(guide.startY - viewed.startY) > 0.05, "remembered guide follows view coordinates");
    auto painted = filters::renderCameraRaw(*source, remembered, {}, nullptr);
    require(painted.raster && baked && sameRaster(*painted.raster, *baked), "OK pixels differ from the guide correction");
    filters::CameraRawSettings unflipped = remembered;
    unflipped.geometry.guides[0] = {expected.startX, 1 - expected.startY, expected.endX, 1 - expected.endY};
    auto mirrored = filters::renderCameraRaw(*source, unflipped, {}, nullptr);
    require(mirrored.raster && differentRaster(*mirrored.raster, *baked), "Y-flipped guide coordinates produce the same correction");
    const auto closed = captureCanvas(*canvas);
    saveShot(closed, "after-ok.png");
    require(!guideInk(sampleDocument(closed, *canvas, start)) && !guideInk(sampleDocument(closed, *canvas, end)), "OK left the guide overlay visible");
}
}
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const std::map<std::string, void (*)()> cases{{"identity_ok", identity_ok}, {"modern_style", modern_style}, {"keyboard_choices", keyboard_choices}, {"commit_ok", commit_ok}, {"commit_auto_white_balance", commit_auto_white_balance}, {"commit_during_native_preview", commit_during_native_preview}, {"native_preview_session", native_preview_session}, {"cancel_keeps", cancel_keeps}, {"texture_grading_session", texture_grading_session}, {"raw_import_history", raw_import_history}, {"hidden_group", hidden_group}, {"dock_and_menu", dock_and_menu}, {"slider_knob_geometry", slider_knob_geometry}, {"guided_lines", guided_lines}};
    try {
        require(argc == 2 && cases.contains(argv[1]), "provide named case");
        cases.at(argv[1])();
        std::cout << "PASS " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
