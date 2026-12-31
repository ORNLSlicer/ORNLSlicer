#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTimer>
#include <cstdlib>

#include "geometry/mesh/mesh_factory.h"
#include "managers/preferences_manager.h"
#include "test_utils.h"
#include "utilities/theme_tool.h"
#include "windows/dialogs/boolean_operation_dialog.h"

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QApplication::setStyle(QStyleFactory::create("fusion"));
    Q_INIT_RESOURCE(configs);
    Q_INIT_RESOURCE(icons);
    Q_INIT_RESOURCE(styles);
    bool passed       = ORNL::Theme::initializeFonts();
    const auto expect = [&](bool condition, const char* message) {
        passed &= ORNL::Testing::expect(condition, message);
    };
    auto first  = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(10000, 10000, 10000));
    auto second = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(10000, 10000, 10000));
    QMatrix4x4 transform;
    transform.translate(5000, 0, 0);
    second->setTransformation(transform);
    const auto snapshot = [](const QSharedPointer<ORNL::ClosedMesh>& mesh) {
        return ORNL::MeshBoolean::Operand {mesh->originalVertices(), mesh->originalFaces(), mesh->transformation()};
    };
    QWidget root;
    const auto preferences = ORNL::PreferencesManager::getInstance();
    int theme_index        = 0;
    for (auto theme : {ORNL::ThemeName::kLightMode, ORNL::ThemeName::kDarkMode}) {
        preferences->setTheme(theme);
        QApplication::setPalette(preferences->getTheme().getPalette());
        QFile stylesheet(preferences->getTheme().getFolderPath() + "style.qss");
        if (!stylesheet.open(QIODevice::ReadOnly)) return EXIT_FAILURE;
        root.setStyleSheet(stylesheet.readAll());
        ORNL::BooleanOperationDialog dialog(&root);
        int heartbeats = 0;
        QTimer heartbeat;
        QObject::connect(&heartbeat, &QTimer::timeout, &dialog, [&] { ++heartbeats; });
        heartbeat.start(0);
        QTimer::singleShot(0, &dialog, [&] {
            if (argc > 1) {
                QDir().mkpath(argv[1]);
                expect(dialog.grab().save(QString("%1/progress-%2.png").arg(argv[1]).arg(theme_index)),
                       "Could not capture boolean progress dialog.");
            }
        });
        QString error;
        auto result = dialog.compute({snapshot(first), snapshot(second)}, ORNL::MeshBoolean::Operation::kUnion, &error);
        heartbeat.stop();
        expect(!result.isNull() && error.isEmpty() && ORNL::Testing::near(result->volume()() / 1e9, 1500, 0.001),
               "The background calculation must return the expected solid.");
        expect(heartbeats > 0 && dialog.findChild<QProgressBar*>()->value() == 100,
               "UI events must continue during computation and successful progress must finish at 100.");
        ++theme_index;
    }
    auto detailed = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateCylinderMesh(10000, 20000, 512));
    for (bool close_window : {false, true}) {
        ORNL::BooleanOperationDialog dialog(&root);
        bool cancelled = false;
        QTimer::singleShot(0, &dialog, [&] {
            if (close_window)
                dialog.close();
            else
                dialog.findChild<QPushButton*>("cancelBoolean")->click();
            cancelled = true;
            expect(dialog.isVisible() && !dialog.findChild<QPushButton*>("cancelBoolean")->isEnabled(),
                   "Cancellation must keep the dialog alive until worker cleanup finishes.");
        });
        QString error = "Old error";
        auto result =
            dialog.compute({snapshot(detailed), snapshot(second)}, ORNL::MeshBoolean::Operation::kDifference, &error);
        expect(cancelled && result.isNull() && error.isEmpty(),
               "Cancel and window close must discard the result without a failure message.");
    }
    ORNL::BooleanOperationDialog invalid(&root);
    QString error;
    expect(
        invalid.compute({snapshot(first)}, ORNL::MeshBoolean::Operation::kUnion, &error).isNull() && !error.isEmpty(),
        "Worker validation errors must return to the UI thread.");
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
