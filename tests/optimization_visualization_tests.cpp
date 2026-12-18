#include <QApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QSurfaceFormat>
#include <cstdlib>
#include <type_traits>

#include "graphics/base_view.h"
#include "graphics/objects/printer/cartesian_printer_object.h"
#include "graphics/objects/sphere/seam_object.h"
#include "graphics/support/camera_manager.h"
#include "graphics/view/gcode_view.h"
#include "graphics/view/part_view.h"
#include "managers/preferences_manager.h"
#include "managers/settings/settings_manager.h"
#include "optimizers/optimization_anchor.h"
#include "test_utils.h"
#include "utilities/constants.h"
#include "widgets/gcode_info_control.h"
#include "widgets/main_toolbar.h"
#include "widgets/part_widget/model/part_meta_model.h"
#include "widgets/settings/setting_bar.h"

namespace {
using namespace ORNL;

class OptimizationView : public BaseView {
   public:
    QSharedPointer<CartesianPrinterObject> printer;

   private:
    void initView() override {
        printer = QSharedPointer<CartesianPrinterObject>::create(this, GSM->getGlobal(), false);
        addObject(printer);
        m_camera->setDefaultZoom(printer->getDefaultZoom());
        setTopView();
    }
    void handleLeftClick(QPointF) override {}
};

template <typename View>
class PointView : public View {
   public:
    using View::View;

    bool markerPickable(const QVector3D& position) {
        const QVector3D ndc = (this->projectionMatrix() * this->viewMatrix()).map(position);
        this->handleMouseMove(QPointF(ndc.x(), ndc.y()));
        return this->cursor().shape() == Qt::OpenHandCursor;
    }
};
}  // namespace

int main(int argc, char* argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QSurfaceFormat format;
    format.setVersion(4, 4);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    QApplication::setStyle(QStyleFactory::create("fusion"));
    Q_INIT_RESOURCE(configs);
    Q_INIT_RESOURCE(icons);
    Q_INIT_RESOURCE(styles);
    Q_INIT_RESOURCE(shaders);
    Q_INIT_RESOURCE(textures);

    bool passed       = Theme::initializeFonts();
    const auto expect = [&passed](bool condition, const QString& message) {
        passed &= Testing::expect(condition, message.toStdString());
    };
    if (argc > 1) expect(QDir().mkpath(argv[1]), "Could not create screenshot directory.");
    const auto preferences = PreferencesManager::getInstance();
    preferences->setOptimizationPointsVisibleByDefaultPreference(true);
    auto global = GSM->getGlobal();
    for (const auto& key : {PRS::Dimensions::kXMax, PRS::Dimensions::kYMax, PRS::Dimensions::kZMax})
        global->setSetting(key, 200000.0);
    const QStringList order_keys {PS::Optimizations::kIslandOrder,        PS::Optimizations::kPathOrder,
                                  PS::Optimizations::kPerimeterPathOrder, PS::Optimizations::kInsetPathOrder,
                                  PS::Optimizations::kSkinPathOrder,      PS::Optimizations::kPointOrder};
    const auto reset_orders = [&] {
        for (const auto& key : order_keys) global->setSetting(key, 0);
        global->setSetting(PS::Slicing::kSlicingMode, 0);
        global->setSetting(PS::Optimizations::kEnableSecondCustomLocation, false);
    };
    reset_orders();
    const QList<QStringList> coordinates {
        {PS::Optimizations::kCustomIslandXLocation, PS::Optimizations::kCustomIslandYLocation,
         PS::Optimizations::kCustomIslandZLocation},
        {PS::Optimizations::kCustomPathXLocation, PS::Optimizations::kCustomPathYLocation,
         PS::Optimizations::kCustomPathZLocation},
        {PS::Optimizations::kCustomPointXLocation, PS::Optimizations::kCustomPointYLocation,
         PS::Optimizations::kCustomPointZLocation},
        {PS::Optimizations::kCustomPointSecondXLocation, PS::Optimizations::kCustomPointSecondYLocation,
         PS::Optimizations::kCustomPointSecondZLocation}};
    for (int i = 0; i < coordinates.size(); ++i) {
        global->setSetting(coordinates[i][0], 50000.0 + (i % 2) * 100000.0);
        global->setSetting(coordinates[i][1], 50000.0 + (i / 2) * 100000.0);
        global->setSetting(coordinates[i][2], 1000.0 * (i + 1));
    }

    QWidget parent;
    parent.resize(Constants::UI::MainWindow::kViewWidgetSize);
    MainToolbar toolbar(&parent);
    parent.show();
    SettingBar bar({});
    // Match the toolbar's MainWindow wiring.
    QObject::connect(&bar, &SettingBar::selectedVisualizationSettingsChanged, &toolbar,
                     &MainToolbar::updateOptimizationSettings);
    QAction* action = nullptr;
    for (auto* candidate : toolbar.actions())
        if (candidate->text() == "Show Optimization Points") action = candidate;
    if (!Testing::expect(action != nullptr, "The toolbar must expose optimization point visualization."))
        return EXIT_FAILURE;
    bool seams_shown = false;
    QObject::connect(&toolbar, &MainToolbar::showSeams, [&](bool show) { seams_shown = show; });
    QSharedPointer<SettingsBase> displayed_settings;
    QObject::connect(&bar, &SettingBar::selectedVisualizationSettingsChanged,
                     [&](QSharedPointer<SettingsBase> sb) { displayed_settings = sb; });

    OptimizationView view;
    const bool render = QApplication::platformName() == "xcb";
    if (render) {
        view.resize(700, 600);
        view.show();
        app.processEvents();
        if (!Testing::expect(view.isValid(), "The rendering regression requires an OpenGL context."))
            return EXIT_FAILURE;
        QObject::connect(&bar, &SettingBar::selectedVisualizationSettingsChanged, &view,
                         [&](QSharedPointer<SettingsBase> sb) { view.printer->updateFromSettings(sb); });
        QObject::connect(&toolbar, &MainToolbar::showSeams, &view,
                         [&](bool show) { view.printer->setSeamsHidden(!show); });
    }
    const auto select = [&](QList<QSharedPointer<SettingsBase>> locals    = {},
                            QList<QSharedPointer<SettingsBase>> inherited = {}) {
        bar.settingsBasesSelected(qMakePair(QString("Selection"), locals), inherited);
    };
    const auto check = [&](bool available, const QList<int>& visible, const QString& context) {
        for (int tab : {1, 0}) {
            toolbar.setView(tab);
            expect(action->isEnabled() == available,
                   context + ": switching between part and G-code views must preserve availability.");
        }
        expect(action->isEnabled() == available, context + ": toolbar availability must match effective settings.");
        expect(action->isChecked() == available && seams_shown == available,
               context + ": default visibility must follow availability.");
        const auto locations = OptimizationAnchor::customLocations(displayed_settings);
        const QList<bool> applicable {locations.island, locations.path, locations.point, locations.second_point};
        for (int i = 0; i < applicable.size(); ++i)
            expect(applicable[i] == visible.contains(i), context + ": only applicable custom locations may be shown.");
        if (!render) return;
        int count          = 0;
        int shown_children = 0;
        for (const auto& child : view.printer->children()) {
            if (!child->hidden()) ++shown_children;
            auto marker = child.dynamicCast<SeamObject>();
            if (marker.isNull() || marker->hidden()) continue;
            ++count;
            bool matched = false;
            for (int index : visible) {
                QVector3D expected(displayed_settings->setting<double>(coordinates[index][0]),
                                   displayed_settings->setting<double>(coordinates[index][1]),
                                   displayed_settings->setting<double>(coordinates[index][2]));
                if (displayed_settings->setting<int>(PS::Slicing::kSlicingMode) == 1) expected.setZ(0);
                matched |= (marker->translation() - expected * Constants::OpenGL::kObjectToView -
                            QVector3D(0, 0, view.printer->printerCenter().z()))
                               .length() < 0.00001f;
            }
            expect(matched, context + ": visible markers must use the configured XYZ coordinates.");
        }
        expect(count == visible.size(), context + ": only applicable markers should be displayed.");
        expect(shown_children == 2 + visible.size() * 2,
               context + ": each visible marker must have a visible guide; unused guides must be hidden.");
    };
    select();
    check(false, {}, "No custom location");

    struct Scenario {
        QString key;
        int value;
        int marker;
    };
    const QList<Scenario> scenarios {{order_keys[0], 6, 0}, {order_keys[1], 5, 1}, {order_keys[2], 6, 1},
                                     {order_keys[3], 6, 1}, {order_keys[4], 6, 1}, {order_keys[5], 4, 2},
                                     {order_keys[5], 5, 2}};
    for (auto theme : {ThemeName::kLightMode, ThemeName::kDarkMode}) {
        preferences->setTheme(theme);
        QApplication::setPalette(preferences->getTheme().getPalette());
        QFile style(preferences->getTheme().getFolderPath() + "style.qss");
        if (!Testing::expect(style.open(QIODevice::ReadOnly), "Could not load the application stylesheet."))
            return EXIT_FAILURE;
        parent.setStyleSheet(style.readAll());
        toolbar.setupStyle();
        view.setupStyle();
        const auto snapshot = [&](const QString& name) {
            if (argc < 2) return;
            const QString prefix = QString(argv[1]) + (theme == ThemeName::kLightMode ? "/light-" : "/dark-") + name;
            app.processEvents();
            expect(toolbar.grab().save(prefix + "-toolbar.png"), "Could not save toolbar screenshot.");
            if (render) expect(view.grabFramebuffer().save(prefix + "-points.png"), "Could not save point screenshot.");
        };
        for (const auto& scenario : scenarios) {
            reset_orders();
            global->setSetting(scenario.key, scenario.value);
            select();
            check(true, {scenario.marker}, scenario.key + " global");
            global->setSetting(scenario.key, 0);
            auto local = QSharedPointer<SettingsBase>::create();
            local->setSetting(scenario.key, scenario.value);
            select({local});
            check(true, {scenario.marker}, scenario.key + " part override");
            if (scenario.key == PS::Optimizations::kPerimeterPathOrder) snapshot("part-perimeter");
            // An unrelated edit must not temporarily clear the local visualization toggle.
            bar.restoreSettingValue(PS::Optimizations::kCustomPathXLocation);
            check(true, {scenario.marker}, scenario.key + " after edit/restore");
            auto layer = QSharedPointer<SettingsBase>::create();
            select({layer}, {local});
            check(true, {scenario.marker}, scenario.key + " inherited layer");
            layer->setSetting(scenario.key, 0);
            bar.restoreSettingValue(scenario.key);
            check(false, {}, scenario.key + " layer disables custom location");
            layer->remove(scenario.key);
            bar.restoreSettingValue(scenario.key);
            check(true, {scenario.marker}, scenario.key + " layer reset to inherited");
            select();
            check(false, {}, scenario.key + " deselection");
        }
        snapshot("unavailable");
    }

    for (int point_order : {4, 5}) {
        reset_orders();
        global->setSetting(PS::Optimizations::kPointOrder, point_order);
        global->setSetting(PS::Optimizations::kEnableSecondCustomLocation, true);
        select();
        check(true, {2, 3}, "Second custom point");
        global->setSetting(PS::Optimizations::kEnableSecondCustomLocationEveryTwo, true);
        bar.restoreSettingValue(PS::Optimizations::kEnableSecondCustomLocationEveryTwo);
        check(true, {2, 3}, "Alternating every two layers");
        global->setSetting(PS::Slicing::kSlicingMode, 1);
        global->setSetting(PS::Slicing::kCylindricalPathPattern, 0);
        select();
        check(true, {2, 3}, "Radial retains configured alternating point locations");
        global->setSetting(PS::Optimizations::kEnableSecondCustomLocation, false);
        bar.restoreSettingValue(PS::Optimizations::kEnableSecondCustomLocation);
        check(true, {2}, "Radial without a second point");
        global->setSetting(PS::Slicing::kCylindricalPathPattern, 1);
        bar.restoreSettingValue(PS::Slicing::kCylindricalPathPattern);
        check(false, {}, "Helical ignores custom points");
    }
    reset_orders();
    global->setSetting(PS::Optimizations::kEnableSecondCustomLocation, true);
    select();
    check(false, {}, "Second point flag alone does not activate visualization");
    auto custom_part = QSharedPointer<SettingsBase>::create();
    custom_part->setSetting(PS::Optimizations::kPerimeterPathOrder, 6);
    custom_part->setSetting(PS::Optimizations::kCustomPathXLocation, 90000.0);
    custom_part->setSetting(PS::Optimizations::kCustomPathZLocation, 7000.0);
    auto plain_part = QSharedPointer<SettingsBase>::create();
    select({custom_part, plain_part});
    check(true, {1}, "Multiple selection follows the displayed first target and its coordinates");
    select({plain_part, custom_part});
    check(false, {}, "Multiple selection with a non-custom first target");
    global->setSetting(PS::Optimizations::kPerimeterPathOrder, 6);
    plain_part->setSetting(PS::Optimizations::kPerimeterPathOrder, 1);
    select({plain_part});
    check(false, {}, "Part overrides global custom location with a standard optimizer");
    select();
    check(true, {1}, "Deselection restores global custom location");
    reset_orders();
    bar.displayNewSetting({}, QString());
    check(false, {}, "Reloading settings refreshes availability");

    reset_orders();
    for (const auto& scenario : scenarios) global->setSetting(scenario.key, scenario.value);
    select();
    check(true, {0, 1, 2}, "All custom locations together");
    global->setSetting(PS::Slicing::kSlicingMode, 2);
    select();
    check(false, {}, "Image slicing ignores custom locations");

    if (render) {
        reset_orders();
        for (const auto& scenario : scenarios) global->setSetting(scenario.key, scenario.value);
        global->setSetting(PS::Optimizations::kEnableSecondCustomLocation, true);
        select();
        const auto exercise_view = [&](auto& real_view, const QString& name) {
            using View = std::remove_reference_t<decltype(real_view)>;
            real_view.resize(700, 600);
            real_view.show();
            app.processEvents();
            expect(real_view.isValid(), name + ": the real view must initialize OpenGL.");
            if (!real_view.isValid()) return;
            QObject::connect(&bar, &SettingBar::selectedVisualizationSettingsChanged, &real_view,
                             &View::updateOptimizationSettings);
            QObject::connect(&toolbar, &MainToolbar::showSeams, &real_view, &View::showSeams);
            real_view.updateOptimizationSettings(displayed_settings);
            toolbar.syncOptimizationPointVisibility();
            real_view.setTopView();
            for (auto theme : {ThemeName::kLightMode, ThemeName::kDarkMode}) {
                preferences->setTheme(theme);
                QApplication::setPalette(preferences->getTheme().getPalette());
                real_view.setupStyle();
                for (int i = 0; i < coordinates.size(); ++i) {
                    const QVector3D position(global->setting<double>(coordinates[i][0]),
                                             global->setting<double>(coordinates[i][1]),
                                             global->setting<double>(coordinates[i][2]));
                    const auto marker = position * Constants::OpenGL::kObjectToView;
                    expect(real_view.markerPickable(marker),
                           name + ": each visible custom point must be rendered and pickable.");
                    real_view.showSeams(false);
                    expect(!real_view.markerPickable(marker), name + ": hidden points must not be pickable.");
                    real_view.showSeams(true);
                }
                if (argc > 1)
                    expect(
                        real_view.grabFramebuffer().save(QString(argv[1]) + "/" + name +
                                                         (theme == ThemeName::kLightMode ? "-light.png" : "-dark.png")),
                        "Could not save real-view screenshot.");
            }
            real_view.hide();
        };
        PointView<PartView> part_view(global);
        part_view.setModel(QSharedPointer<PartMetaModel>::create());
        exercise_view(part_view, "part-view");
        PointView<GCodeView> gcode_view(global, QSharedPointer<GCodeInfoControl>::create());
        exercise_view(gcode_view, "gcode-view");
    }

    reset_orders();
    global->setSetting(PS::Optimizations::kPerimeterPathOrder, 6);
    select();
    action->trigger();
    expect(!action->isChecked() && !seams_shown, "Manually hiding points must hide the visualization.");
    bar.restoreSettingValue(PS::Optimizations::kCustomPathXLocation);
    expect(!action->isChecked() && !seams_shown, "Editing settings must preserve the user's hidden preference.");
    action->trigger();
    expect(action->isChecked() && seams_shown, "Manually showing points must restore the visualization.");
    reset_orders();
    select();
    expect(!action->isEnabled() && !action->isChecked() && !seams_shown,
           "Removing the final custom location must deactivate the button and hide all markers.");
    preferences->setOptimizationPointsVisibleByDefaultPreference(false);
    MainToolbar hidden_toolbar(&parent);
    global->setSetting(PS::Optimizations::kPointOrder, 4);
    hidden_toolbar.updateOptimizationSettings(global);
    bool hidden = false;
    QObject::connect(&hidden_toolbar, &MainToolbar::showSeams, [&](bool show) { hidden = !show; });
    hidden_toolbar.syncOptimizationPointVisibility();
    expect(hidden, "The default-hidden preference must leave available points hidden.");
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
