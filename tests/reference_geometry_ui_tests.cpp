#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHBoxLayout>
#include <QImage>
#include <QMenu>
#include <QMouseEvent>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QSurfaceFormat>
#include <QThread>
#include <QTimer>
#include <cstdlib>
#include <iostream>

#include "geometry/mesh/closed_mesh.h"
#include "geometry/mesh/mesh_factory.h"
#include "geometry/segments/line.h"
#include "graphics/view/gcode_view.h"
#include "graphics/view/part_view.h"
#include "managers/preferences_manager.h"
#include "managers/session_manager.h"
#include "managers/settings/settings_manager.h"
#include "test_utils.h"
#include "utilities/constants.h"
#include "utilities/theme_tool.h"
#include "widgets/gcode_widget.h"
#include "widgets/part_widget/part_widget.h"

namespace {
int changedPixels(const QImage& first, const QImage& second) {
    if (first.isNull() || first.size() != second.size()) return -1;
    int changed = 0;
    for (int y = 0; y < first.height(); ++y) {
        for (int x = 0; x < first.width(); ++x) {
            if (first.pixel(x, y) != second.pixel(x, y)) ++changed;
        }
    }
    return changed;
}

QSharedPointer<ORNL::Part> box(const QString& name, ORNL::MeshType type, int length, int width, int height) {
    auto mesh = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(length, width, height));
    mesh->setName(name);
    mesh->setType(type);
    // Match the centered source coordinates produced by model import.
    mesh->center();
    return QSharedPointer<ORNL::Part>::create(mesh, QString(), type);
}
}  // namespace

int main(int argc, char* argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", qEnvironmentVariableIsEmpty("DISPLAY") ? "offscreen" : "xcb");
    QSurfaceFormat format;
    format.setVersion(4, 4);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QApplication::setStyle(QStyleFactory::create("fusion"));
    if (QApplication::platformName() == "offscreen" || QApplication::platformName() == "minimal") {
        std::cerr << "Reference geometry rendering requires a window-system OpenGL context.\n";
        return 77;
    }
    Q_INIT_RESOURCE(configs);
    Q_INIT_RESOURCE(icons);
    Q_INIT_RESOURCE(styles);
    Q_INIT_RESOURCE(shaders);
    Q_INIT_RESOURCE(textures);
    if (!ORNL::Theme::initializeFonts()) return EXIT_FAILURE;
    const auto preferences = ORNL::PreferencesManager::getInstance();
    preferences->setFileShiftPreference(ORNL::PreferenceChoice::kSkipAutomatically);
    preferences->setShouldAlwaysDrop(false);
    const auto settings = ORNL::GSM->getGlobal();
    for (const auto& key : {ORNL::PRS::Dimensions::kXMax, ORNL::PRS::Dimensions::kYMax, ORNL::PRS::Dimensions::kZMax})
        settings->setSetting(key, 200000.0);

    QWidget window;
    auto* layout = new QHBoxLayout(&window);
    auto* parts  = new ORNL::PartWidget(&window);
    auto* gcode  = new ORNL::GCodeWidget(&window);
    layout->addWidget(parts);
    layout->addWidget(gcode);
    auto* part_view = parts->view();
    auto* code_view = gcode->view();
    part_view->setFormat(format);
    code_view->setFormat(format);
    const auto model = parts->getPartMeta();
    gcode->setPartMeta(model);
    window.resize(1500, 800);
    window.show();
    QElapsedTimer timer;
    timer.start();
    while ((!part_view->isValid() || !code_view->isValid()) && timer.elapsed() < 5000) {
        app.processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(10);
    }
    if (!ORNL::Testing::expect(part_view->isValid() && code_view->isValid(),
                               "Reference geometry rendering requires initialized OpenGL views."))
        return EXIT_FAILURE;

    bool passed       = true;
    const auto expect = [&](bool condition, const char* message) {
        passed &= ORNL::Testing::expect(condition, message);
    };
    const auto build = box("Printable part", ORNL::MeshType::kBuild, 20000, 20000, 10000);
    const auto mold  = box("Reference mold", ORNL::MeshType::kReference, 80000, 60000, 15000);
    for (const auto& part : {build, mold}) {
        ORNL::CSM->addPart(part, false);
        parts->add(part);
    }
    const auto reference = model->lookupByPointer(mold);
    reference->setTranslation(QVector3D(0.6f, 0.7f, 0.1f));
    reference->setRotation(QQuaternion::fromEulerAngles(0, 0, 20), true);
    reference->setScale(QVector3D(1.0f, 1.2f, 1.0f));
    auto segment = QSharedPointer<ORNL::LineSegment>::create(ORNL::Point(0.7, 0.8, 0.3), ORNL::Point(1.1, 1.0, 0.3));
    segment->setDisplayInfo(0.02f, 0.45f, 0.01f, ORNL::SegmentDisplayType::kLine, QColor(0, 200, 0), 1, 0);
    gcode->addGCode({{segment}});
    part_view->setTopView();
    code_view->setTopView();
    gcode->showGhosts(false);

    for (const auto theme : {ORNL::ThemeName::kLightMode, ORNL::ThemeName::kDarkMode}) {
        preferences->setTheme(theme);
        QApplication::setPalette(preferences->getTheme().getPalette());
        QFile stylesheet(preferences->getTheme().getFolderPath() + "style.qss");
        expect(stylesheet.open(QIODevice::ReadOnly), "The application theme stylesheet must load.");
        window.setStyleSheet(stylesheet.readAll());
        parts->setupStyle();
        gcode->setupStyle();
        reference->setVisible(false);
        app.processEvents();
        const QImage hidden_model = part_view->grabFramebuffer();
        const QImage hidden_code  = code_view->grabFramebuffer();
        expect(reference->graphicsPart()->hidden(), "Hidden reference geometry must be hidden in the model view.");
        bool toggled = false;
        QTimer::singleShot(0, code_view, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            if (argc > 1) {
                QDir().mkpath(argv[1]);
                menu->grab().save(QString(argv[1]) + (theme == ORNL::ThemeName::kLightMode ? "/gcode-menu-light.png"
                                                                                           : "/gcode-menu-dark.png"));
            }
            for (auto* action : menu->actions()) {
                if (action->text() != "Model Visibility" || !action->menu()) continue;
                for (auto* choice : action->menu()->actions()) {
                    if (choice->text() == mold->name()) {
                        choice->trigger();
                        toggled = true;
                    }
                }
            }
            menu->close();
        });
        const QPointF click(8, 8);
        const QPointF global = code_view->mapToGlobal(click.toPoint());
        QMouseEvent press(QEvent::MouseButtonPress, click, global, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, click, global, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(code_view, &press);
        QApplication::sendEvent(code_view, &release);
        expect(toggled && reference->isVisible(),
               "GCode View must restore hidden reference models through its context menu.");
        app.processEvents();
        const QImage visible_model = part_view->grabFramebuffer();
        const QImage visible_code  = code_view->grabFramebuffer();
        expect(changedPixels(hidden_model, visible_model) > 200,
               "Showing the mold must visibly change the model view in both themes.");
        expect(changedPixels(hidden_code, visible_code) > 200,
               "Reference geometry must appear beside toolpaths with regular model ghosts disabled.");
        gcode->showGhosts(false);
        expect(changedPixels(visible_code, code_view->grabFramebuffer()) == 0,
               "Turning regular ghosts off must preserve visible reference geometry.");
        reference->setTransparency(100);
        expect(changedPixels(visible_code, code_view->grabFramebuffer()) > 200,
               "Reference transparency changes must reach the toolpath view.");
        reference->setTransparency(255);
        const auto transform = reference->transformation();
        reference->setTranslation(reference->translation() + QVector3D(0.3f, 0, 0));
        expect(changedPixels(visible_code, code_view->grabFramebuffer()) > 200,
               "Moving reference geometry must update its toolpath overlay.");
        reference->setTransformation(transform);
        if (argc > 1) {
            const QString prefix =
                QString(argv[1]) + (theme == ORNL::ThemeName::kLightMode ? "/reference-light" : "/reference-dark");
            QDir().mkpath(argv[1]);
            expect(hidden_model.save(prefix + "-model-hidden.png") &&
                       hidden_code.save(prefix + "-toolpath-hidden.png") &&
                       visible_model.save(prefix + "-model-visible.png") &&
                       visible_code.save(prefix + "-toolpath-visible.png"),
                   "Could not save reference geometry before/after screenshots.");
        }
        reference->setVisible(false);
        reference->resetTransformation();
        expect(reference->graphicsPart()->hidden() && changedPixels(hidden_code, code_view->grabFramebuffer()) == 0,
               "Reloading a hidden reference must keep it hidden in both views.");
        reference->setTransformation(transform);
    }
    reference->setTranslation(QVector3D(10, 10, 10));
    expect(!part_view->floatingParts().contains(mold) && !part_view->externalParts().contains(mold),
           "Reference geometry must not produce print placement warnings.");
    gcode->clear();
    parts->clear();
    ORNL::CSM->clearParts();
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
