#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTimer>
#include <QUndoStack>
#include <QWidgetAction>
#include <cstdlib>

#include "geometry/mesh/closed_mesh.h"
#include "geometry/mesh/mesh_factory.h"
#include "geometry/mesh/open_mesh.h"
#include "managers/preferences_manager.h"
#include "managers/session_manager.h"
#include "test_utils.h"
#include "utilities/constants.h"
#include "utilities/theme_tool.h"
#include "widgets/main_toolbar.h"
#include "widgets/part_widget/part_control/part_control.h"
#include "widgets/part_widget/right_click_menu.h"

namespace {
QSharedPointer<ORNL::PartMetaItem> addBox(QSharedPointer<ORNL::PartMetaModel> model, const QString& name,
                                          ORNL::MeshType type, float x) {
    auto mesh = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(10000, 10000, 10000));
    mesh->setName(name);
    mesh->setType(type);
    QMatrix4x4 transform;
    transform.translate(x, 0, 0);
    mesh->setTransformation(transform);
    auto part = QSharedPointer<ORNL::Part>::create(mesh, QString(), type);
    ORNL::CSM->addPart(part, false);
    auto item = model->newItem(part);
    transform(0, 3) *= ORNL::Constants::OpenGL::kObjectToView;
    item->setTransformation(transform);
    return item;
}

bool trigger(ORNL::RightClickMenu& menu, const QList<QSharedPointer<ORNL::PartMetaItem>>& items, const QString& text,
             const QString& target = {}) {
    bool triggered = false;
    bool failed    = false;
    QTimer warnings;
    QObject::connect(&warnings, &QTimer::timeout, &menu, [&] {
        if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ORNL::Testing::expect(false, warning->text().toStdString());
            failed = true;
            warning->accept();
        }
    });
    warnings.start(50);
    QTimer::singleShot(0, &menu, [&] {
        for (auto* action : menu.actions()) {
            if (action->text() != text || !action->isEnabled()) continue;
            if (target.isEmpty()) {
                action->trigger();
                triggered = true;
            }
            else if (action->menu()) {
                for (auto* choice : action->menu()->actions()) {
                    if (choice->text() == target && choice->isEnabled()) {
                        choice->trigger();
                        triggered = true;
                        break;
                    }
                }
            }
            break;
        }
        menu.close();
    });
    menu.show(QPointF(10, 10), items);
    return triggered && !failed;
}
}  // namespace

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QApplication::setStyle(QStyleFactory::create("fusion"));
    QStandardPaths::setTestModeEnabled(true);
    Q_INIT_RESOURCE(configs);
    Q_INIT_RESOURCE(icons);
    Q_INIT_RESOURCE(styles);
    bool passed       = ORNL::Theme::initializeFonts();
    const auto expect = [&](bool condition, const char* message) {
        passed &= ORNL::Testing::expect(condition, message);
    };

    QWidget parent;
    ORNL::PartControl control(&parent);
    QUndoStack undo;
    auto model = QSharedPointer<ORNL::PartMetaModel>::create();
    model->setUndoStack(&undo);
    control.setModel(model);
    auto box  = addBox(model, "Box", ORNL::MeshType::kBuild, 0);
    auto mold = addBox(model, "Mold", ORNL::MeshType::kReference, 5000);
    control.show();
    auto* tree = control.findChild<ORNL::PartControlTreeWidget*>();
    tree->selectAll();
    app.processEvents();
    bool union_enabled = false;
    QTimer::singleShot(0, &control, [&] {
        auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!popup) return;
        for (auto* action : popup->actions())
            if (action->text() == "Union Selected Models") union_enabled = action->isEnabled();
        popup->close();
    });
    const QPoint row = tree->visualItemRect(tree->topLevelItem(0)).center();
    QMouseEvent right_press(QEvent::MouseButtonPress, row, tree->viewport()->mapToGlobal(row), Qt::RightButton,
                            Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &right_press);
    QContextMenuEvent context(QContextMenuEvent::Mouse, row, tree->viewport()->mapToGlobal(row));
    QApplication::sendEvent(tree->viewport(), &context);
    expect(union_enabled && model->selectedItems().size() == 2,
           "Right-clicking either selected solid must retain both operands and enable Union.");
    ORNL::RightClickMenu menu(&control);
    const auto explains_disabled_union = [&](const QString& reason) {
        bool disabled  = false;
        bool explained = false;
        QTimer::singleShot(0, &menu, [&] {
            for (auto* action : menu.actions()) {
                if (action->text() == "Union Selected Models") disabled = !action->isEnabled();
                if (auto* widget_action = qobject_cast<QWidgetAction*>(action)) {
                    auto* label = qobject_cast<QLabel*>(widget_action->defaultWidget());
                    if (action->isVisible() && label && label->text().contains(reason)) explained = true;
                }
            }
            if (argc > 1) menu.grab().save(QString(argv[1]) + "/union-unavailable.png");
            menu.close();
        });
        menu.show(QPointF(10, 10), {box, mold});
        return disabled && explained;
    };
    box->setMeshType(ORNL::MeshType::kSettings);
    expect(explains_disabled_union("switch to Build or Reference"),
           "An unsupported role must explain why Union is disabled.");
    box->setMeshType(ORNL::MeshType::kBuild);
    const auto closed_mesh = box->part()->rootMesh();
    box->part()->setRootMesh(
        QSharedPointer<ORNL::OpenMesh>::create(ORNL::MeshFactory::CreateOpenTopBoxMesh(10000, 10000, 10000)));
    expect(explains_disabled_union("require a closed solid"),
           "An open imported surface must explain why Union is disabled.");
    box->part()->setRootMesh(closed_mesh);
    expect(trigger(menu, {box}, "Switch to Reference") && box->meshType() == ORNL::MeshType::kReference,
           "Imported models must be convertible to reference geometry from the context menu.");
    expect(trigger(menu, {box}, "Switch to Build") && box->meshType() == ORNL::MeshType::kBuild,
           "Reference models must be convertible back to build models.");
    expect(trigger(menu, {mold}, "Show Model") && !mold->isVisible(),
           "Show Model must hide a reference without changing its role.");
    expect(mold->meshType() == ORNL::MeshType::kReference && trigger(menu, {mold}, "Show Model") && mold->isVisible(),
           "A hidden reference must be showable again from its object-list context menu.");

    ORNL::MainToolbar toolbar(&parent);
    bool loaded_reference = false;
    QObject::connect(&toolbar, &ORNL::MainToolbar::loadModel, &parent,
                     [&](ORNL::MeshType type) { loaded_reference = type == ORNL::MeshType::kReference; });
    for (auto* action : toolbar.actions()) {
        if (action->text() != "Load Model" || !action->menu()) continue;
        for (auto* choice : action->menu()->actions()) {
            if (choice->text() == "Load Reference Model") choice->trigger();
        }
    }
    expect(loaded_reference, "The import menu must request a reference model directly.");

    if (argc > 1) expect(QDir().mkpath(argv[1]), "Could not create geometry UI screenshot directory.");
    const auto preferences = ORNL::PreferencesManager::getInstance();
    int theme_index        = 0;
    for (auto theme : {ORNL::ThemeName::kLightMode, ORNL::ThemeName::kDarkMode}) {
        preferences->setTheme(theme);
        QApplication::setPalette(preferences->getTheme().getPalette());
        QFile stylesheet(preferences->getTheme().getFolderPath() + "style.qss");
        if (!stylesheet.open(QIODevice::ReadOnly)) return EXIT_FAILURE;
        parent.setStyleSheet(stylesheet.readAll());
        control.setupStyle();
        toolbar.setupStyle();
        app.processEvents();
        QTimer::singleShot(0, &menu, [&] {
            if (argc > 1)
                expect(menu.grab().save(QString("%1/geometry-menu-%2.png").arg(argv[1]).arg(theme_index)),
                       "Could not capture the geometry context menu.");
            for (auto* action : menu.actions()) {
                if (action->text() != "Subtract Selected Models From") continue;
                expect(action->isEnabled() && action->menu() && action->menu()->actions().size() == 2,
                       "Subtraction must offer explicit targets for both selected models.");
            }
            menu.close();
        });
        menu.show(QPointF(10, 10), {box, mold});
        ++theme_index;
    }

    const auto before_cancel           = ORNL::CSM->partsJson();
    const auto selection_before_cancel = model->selectedItems();
    const int undo_before_cancel       = undo.count();
    bool cancelled                     = false;
    QTimer::singleShot(0, &menu, [&] {
        QTimer::singleShot(0, &menu, [&] {
            auto* progress = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (progress && progress->objectName() == "booleanProgressDialog") {
                if (argc > 1) progress->grab().save(QString(argv[1]) + "/menu-boolean-progress.png");
                cancelled = true;
                progress->reject();
            }
        });
        for (auto* action : menu.actions())
            if (action->text() == "Union Selected Models") action->trigger();
        menu.close();
    });
    menu.show(QPointF(10, 10), {box, mold});
    expect(cancelled && ORNL::CSM->partsJson() == before_cancel && undo.count() == undo_before_cancel &&
               model->selectedItems() == selection_before_cancel,
           "Cancelling the real menu operation must preserve scene geometry, roles, visibility, selection, and undo "
           "history.");
    expect(trigger(menu, {box, mold}, "Union Selected Models"), "The union action must be usable for a selection.");
    expect(model->items().size() == 3 && box->meshType() == ORNL::MeshType::kReference &&
               mold->meshType() == ORNL::MeshType::kReference,
           "Union must create a new build result and retain the original models as references.");
    undo.undo();
    expect(model->items().size() == 2 && box->meshType() == ORNL::MeshType::kBuild,
           "Undoing union must restore the original build model.");
    expect(trigger(menu, {mold, box}, "Subtract Selected Models From", "Box"),
           "Subtraction must use the explicitly chosen target, regardless of selection order.");
    expect(model->items().size() == 3 && box->meshType() == ORNL::MeshType::kReference,
           "Subtraction must create a build result while retaining its operands.");
    undo.clear();
    model->clearItems();
    ORNL::CSM->clearParts();
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
