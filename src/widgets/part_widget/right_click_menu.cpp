#include "widgets/part_widget/right_click_menu.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QWidgetAction>
#include <algorithm>
#include <cmath>

#include <qaction.h>
#include <qicon.h>
#include <qlist.h>
#include <qmenu.h>
#include <qnamespace.h>
#include <qobject.h>
#include <qpoint.h>
#include <qsharedpointer.h>
#include <qslider.h>
#include <qwidget.h>

#include "managers/preferences_manager.h"
#include "managers/session_manager.h"
#include "utilities/constants.h"
#include "utilities/dialog_utils.h"
#include "utilities/enums.h"
#include "widgets/part_widget/model/part_meta_item.h"
#include "widgets/part_widget/model/part_meta_model.h"
#include "windows/dialogs/boolean_operation_dialog.h"

namespace ORNL {
namespace {
QString meshTypeText(MeshType type) {
    switch (type) {
        case MeshType::kBuild:
            return "Build";
        case MeshType::kClipping:
            return "Clipper";
        case MeshType::kSettings:
            return "Setting";
        case MeshType::kSupport:
            return "Support";
        case MeshType::kReference:
            return "Reference";
    }

    return "Unknown";
}

QString sourceFilePath(QSharedPointer<Part> part) {
    if (part.isNull()) return QString();

    if (!part->sourceFilePath().isEmpty()) return part->sourceFilePath();

    if (!part->rootMesh().isNull()) return part->rootMesh()->path();

    return QString();
}

QString fileTypeText(const QString& path) {
    if (path.isEmpty()) return "Generated";

    const QString suffix = QFileInfo(path).suffix().toUpper();
    return suffix.isEmpty() ? "Unknown" : suffix;
}

int triangleCount(QSharedPointer<Part> part) {
    if (part.isNull()) return 0;

    int count = 0;
    for (auto mesh : part->meshes()) {
        if (mesh.isNull()) continue;

        count += mesh->originalFaces().size();
    }

    return count;
}

bool originalMeshDimensions(QSharedPointer<Part> part, Distance3D& dimensions) {
    if (part.isNull()) return false;

    bool found_vertex = false;
    QVector3D minimum;
    QVector3D maximum;

    for (auto mesh : part->meshes()) {
        if (mesh.isNull()) continue;

        const QVector<MeshVertex> vertices = mesh->originalVertices();
        for (const MeshVertex& vertex : vertices) {
            if (!found_vertex) {
                minimum      = vertex.location;
                maximum      = vertex.location;
                found_vertex = true;
                continue;
            }

            minimum.setX(std::min(minimum.x(), vertex.location.x()));
            minimum.setY(std::min(minimum.y(), vertex.location.y()));
            minimum.setZ(std::min(minimum.z(), vertex.location.z()));
            maximum.setX(std::max(maximum.x(), vertex.location.x()));
            maximum.setY(std::max(maximum.y(), vertex.location.y()));
            maximum.setZ(std::max(maximum.z(), vertex.location.z()));
        }
    }

    if (!found_vertex) return false;

    dimensions = Distance3D(Distance(maximum.x() - minimum.x()), Distance(maximum.y() - minimum.y()),
                            Distance(maximum.z() - minimum.z()));
    return true;
}

QString formatDistance(double microns) {
    const Distance unit = PreferencesManager::getInstance()->getDistanceUnit();
    return QString("%1 %2").arg(QString::number(Distance(microns).to(unit), 'f', 3),
                                PreferencesManager::getInstance()->getDistanceUnitText());
}

QString dimensionsText(double x_microns, double y_microns, double z_microns) {
    return QString("X %1, Y %2, Z %3")
        .arg(formatDistance(x_microns), formatDistance(y_microns), formatDistance(z_microns));
}
}  // namespace

RightClickMenu::RightClickMenu(QWidget* parent) : QMenu(("Context menu"), parent) {
    setToolTipsVisible(true);
    this->setupActions();
    this->setupEvents();
}

void RightClickMenu::setupActions() {
    m_info_action                = new QAction("Info", this);
    m_switch_to_build_action     = new QAction("Switch to Build", this);
    m_switch_to_clipper_action   = new QAction("Switch to Clipper", this);
    m_switch_to_setting_action   = new QAction("Switch to Setting", this);
    m_switch_to_reference_action = new QAction("Switch to Reference", this);
    m_switch_to_reference_action->setToolTip("Use as reference geometry without generating toolpaths.");
    m_show_model_action = new QAction("Show Model", this);
    m_show_model_action->setCheckable(true);
    m_show_model_action->setToolTip("Show this model in Object View and reference geometry in GCode View.");
    m_union_action = new QAction("Union Selected Models", this);
    m_union_action->setToolTip("Create a build model from the combined volume; keep the originals as references.");
    m_lock_part_action            = new QAction("Toggle Part Lock(s)", this);
    m_set_instances_action        = new QAction("Set Number of Instances", this);
    m_reset_transformation_action = new QAction("Reset Transformation", this);
    m_rename_part_action          = new QAction("Rename Part", this);
    m_replace_part_action         = new QAction("Replace Part Model", this);
    m_reload_part_action          = new QAction("Reload Part Model(s)", this);
    m_delete_part_action          = new QAction("Delete Hierarchy", this);
    m_delete_keep_children_action = new QAction("Delete Object(s), Keep Children", this);
    m_detach_action               = new QAction("Detach from Parent", this);
    m_enable_modifier_action      = new QAction("Enable Modifier(s)", this);
    m_disable_modifier_action     = new QAction("Disable Modifier(s)", this);
    m_info_action->setToolTip("Show the model's source file, mesh role, triangle count, and dimensions.");
    m_switch_to_build_action->setToolTip("Generate toolpaths for the selected models.");
    m_switch_to_clipper_action->setToolTip(
        "Use the selected models to remove material from build objects during slicing.");
    m_switch_to_setting_action->setToolTip("Use the selected models as regions with different slicing settings.");
    m_lock_part_action->setToolTip("Lock or unlock the selected models to prevent or allow movement in Object View.");
    m_set_instances_action->setToolTip("Add or remove copies of this object to reach the chosen instance count.");
    m_reset_transformation_action->setToolTip(
        "Restore the selected models to their original position, rotation, and scale.");
    m_rename_part_action->setToolTip("Change this object's name in the project.");
    m_replace_part_action->setToolTip("Choose a different model file to replace this object's geometry.");
    m_reload_part_action->setToolTip("Reload the selected models from their source files.");
    m_delete_part_action->setToolTip("Delete the selected objects and all of their children from the project.");
    m_disable_modifier_action->setToolTip("Stop applying the selected clipping or settings modifiers during slicing.");
    m_delete_keep_children_action->setToolTip(
        "Keep children in place; modifiers whose target changes become inactive.");
    m_detach_action->setToolTip(
        "Keep the current position. Enabled detached clipping/settings meshes apply to all build objects.");
    m_enable_modifier_action->setToolTip("Enable modifiers for their parent, or all build objects when unparented.");

    m_info_action->setIcon(QIcon(":/icons/info.png"));
    m_switch_to_build_action->setIcon(QIcon(":/icons/print_head.png"));
    m_switch_to_clipper_action->setIcon(QIcon(":/icons/clip.png"));
    m_switch_to_setting_action->setIcon(QIcon(":/icons/settings_black.png"));
    m_switch_to_reference_action->setIcon(QIcon(":/icons/model_ghosts_black.png"));
    m_lock_part_action->setIcon(QIcon(":/icons/lock.png"));
    m_set_instances_action->setIcon(QIcon(":/icons/copy_black.png"));
    m_reset_transformation_action->setIcon(QIcon(":/icons/restore.png"));
    m_rename_part_action->setIcon(QIcon(":/icons/rename.png"));
    m_replace_part_action->setIcon(QIcon(":/icons/folder_black.png"));
    m_reload_part_action->setIcon(QIcon(":/icons/file_refresh_black.png"));
    m_delete_part_action->setIcon(QIcon(":/icons/delete_black.png"));

    this->addAction(m_info_action);
    this->addSeparator();
    this->addAction(m_switch_to_build_action);
    this->addAction(m_switch_to_clipper_action);
    this->addAction(m_switch_to_setting_action);
    this->addAction(m_switch_to_reference_action);
    this->addAction(m_show_model_action);
    this->addSeparator();
    this->addAction(m_union_action);
    auto* status       = new QWidgetAction(this);
    auto* status_label = new QLabel(this);
    status_label->setTextFormat(Qt::PlainText);
    status_label->setMargin(6);
    status_label->setStyleSheet("border: none; background: transparent;");
    status->setDefaultWidget(status_label);
    m_boolean_status_action = status;
    this->addAction(status);
    m_subtract_menu = this->addMenu("Subtract Selected Models From");
    m_subtract_menu->setToolTipsVisible(true);
    m_subtract_menu->setToolTip("Choose the model to keep, then subtract all other selected models from it.");
    m_subtract_menu->menuAction()->setToolTip(m_subtract_menu->toolTip());
    this->addSeparator();
    m_parent_menu = this->addMenu("Assign Parent");
    m_parent_menu->setToolTipsVisible(true);
    m_parent_menu->menuAction()->setToolTip(
        "Choose a parent for the selected objects while keeping their current positions.");
    this->addAction(m_detach_action);
    this->addAction(m_enable_modifier_action);
    this->addAction(m_disable_modifier_action);
    this->addSeparator();
    this->addAction(m_lock_part_action);
    this->addAction(m_set_instances_action);
    this->addAction(m_reset_transformation_action);
    this->addAction(m_rename_part_action);
    this->addAction(m_replace_part_action);
    this->addAction(m_reload_part_action);
    this->addAction(m_delete_part_action);
    this->addAction(m_delete_keep_children_action);
    this->addSeparator();

    m_transparency_menu = new QMenu("Transparency", this);
    m_transparency_menu->setToolTipsVisible(true);
    m_transparency_menu->menuAction()->setToolTip("Adjust how transparent the selected models appear.");
    m_transparency_menu->setIcon(QIcon(":/icons/transparency_black.png"));
    m_transparency_menu->setStyleSheet("QMenu{padding: 5px;}");
    this->addMenu(m_transparency_menu);

    QWidgetAction* m_widget_action = new QWidgetAction(this);
    m_transparency_slider          = new QSlider(Qt::Orientation::Horizontal);
    m_transparency_slider->setMinimum(0);
    m_transparency_slider->setMaximum(225);
    m_transparency_slider->setValue(0);
    m_transparency_slider->setMinimumSize(m_transparency_menu->size());
    m_transparency_slider->setTracking(true);
    m_transparency_slider->setToolTip(
        "Drag right to make the selected models more transparent; drag left to make them more opaque.");
    m_widget_action->setToolTip(m_transparency_slider->toolTip());
    m_widget_action->setDefaultWidget(m_transparency_slider);
    m_transparency_menu->addAction(m_widget_action);

    m_wireframe_action = new QAction("Show wireframe", this);
    m_wireframe_action->setToolTip("Show only the triangle edges of the selected models.");
    m_wireframe_action->setIcon(QIcon(":/icons/vector_triangle_black.png"));
    m_wireframe_action->setCheckable(true);
    m_wireframe_action->setChecked(false);
    this->addAction(m_wireframe_action);

    m_solidwireframe_action = new QAction("Show solid wireframe", this);
    m_solidwireframe_action->setToolTip("Show triangle edges over the solid surfaces of the selected models.");
    m_solidwireframe_action->setIcon(QIcon(":/icons/vector_triangle_black_solid.png"));
    m_solidwireframe_action->setCheckable(true);
    m_solidwireframe_action->setChecked(false);
    this->addAction(m_solidwireframe_action);
}

void RightClickMenu::setupEvents() {
    connect(m_info_action, &QAction::triggered, this, &RightClickMenu::showInfoDialog);

    connect(m_switch_to_build_action, &QAction::triggered, this, [this]() {
        m_switch_to_build_action->setDisabled(true);
        m_switch_to_setting_action->setDisabled(false);
        m_switch_to_clipper_action->setDisabled(false);

        for (auto item : m_selected_items) { item->setMeshType(MeshType::kBuild); }
    });

    connect(m_switch_to_clipper_action, &QAction::triggered, this, [this]() {
        m_switch_to_build_action->setDisabled(false);
        m_switch_to_setting_action->setDisabled(false);
        m_switch_to_clipper_action->setDisabled(true);

        for (auto item : m_selected_items) { item->setMeshType(MeshType::kClipping); }
    });

    connect(m_switch_to_setting_action, &QAction::triggered, this, [this]() {
        m_switch_to_build_action->setDisabled(false);
        m_switch_to_setting_action->setDisabled(true);
        m_switch_to_clipper_action->setDisabled(false);

        for (auto item : m_selected_items) { item->setMeshType(MeshType::kSettings); }
    });

    connect(m_switch_to_reference_action, &QAction::triggered, this, [this]() {
        for (auto item : m_selected_items) { item->setMeshType(MeshType::kReference); }
    });
    connect(m_show_model_action, &QAction::triggered, this, [this](bool visible) {
        for (auto item : m_selected_items) { item->setVisible(visible); }
    });
    connect(m_union_action, &QAction::triggered, this, [this]() {
        if (m_selected_items.isEmpty()) return;
        runBoolean(MeshBoolean::Operation::kUnion, m_selected_items.first());
    });

    connect(m_lock_part_action, &QAction::triggered, this, [this]() {
        for (auto item : m_selected_items) { item->graphicsPart()->setLocked(!item->graphicsPart()->locked()); }
    });

    connect(m_set_instances_action, &QAction::triggered, this, [this]() {
        if (m_selected_items.size() != 1) return;

        QSharedPointer<PartMetaItem> item = m_selected_items.first();
        bool accepted                     = false;
        const int current_count           = item->instanceCount();
        const int instance_count =
            QInputDialog::getInt(this, "Set Number of Instances", "Instances:", current_count, 1, 1000, 1, &accepted);

        if (accepted) item->setInstanceCount(instance_count);
    });

    connect(m_reset_transformation_action, &QAction::triggered, this, [this]() {
        for (auto item : m_selected_items) item->resetTransformation();
    });

    connect(m_rename_part_action, &QAction::triggered, this, [this]() {
        QSharedPointer<PartMetaItem> item = m_selected_items.first();
        const QString new_name =
            DialogUtils::promptForName(this, tr("Rename Part"), item->part()->name(), item->part());

        if (new_name.isEmpty() || new_name == item->part()->name()) return;

        item->renamePart(new_name);
    });

    connect(m_replace_part_action, &QAction::triggered, this, [this]() {
        QString filepath = QFileDialog::getOpenFileName(
            nullptr, QObject::tr("Open model file"), CSM->getMostRecentModelLocation(), DialogUtils::modelFileFilter());

        if (filepath.isNull()) { return; }

        m_selected_items.first()->replaceInModel(filepath);
    });

    connect(m_reload_part_action, &QAction::triggered, this, [this]() {
        for (auto item : m_selected_items) { item->reloadInModel(); }
    });

    connect(m_delete_part_action, &QAction::triggered, this, [this]() {
        if (!m_selected_items.isEmpty()) m_selected_items.first()->model()->deleteItems(m_selected_items, true);
        m_selected_items.clear();
    });

    connect(m_delete_keep_children_action, &QAction::triggered, this, [this]() {
        if (!m_selected_items.isEmpty()) m_selected_items.first()->model()->deleteItems(m_selected_items, false);
        m_selected_items.clear();
    });
    connect(m_detach_action, &QAction::triggered, this, [this]() {
        if (!m_selected_items.isEmpty()) m_selected_items.first()->model()->reparentItems(m_selected_items, nullptr);
    });
    connect(m_enable_modifier_action, &QAction::triggered, this, [this]() {
        if (!m_selected_items.isEmpty()) m_selected_items.first()->model()->setModifiersEnabled(m_selected_items, true);
    });
    connect(m_disable_modifier_action, &QAction::triggered, this, [this]() {
        if (!m_selected_items.isEmpty())
            m_selected_items.first()->model()->setModifiersEnabled(m_selected_items, false);
    });

    connect(m_transparency_slider, &QSlider::valueChanged, this, [this](int value) {
        for (auto item : m_selected_items) { item->setTransparency(255 - value); }
    });

    connect(m_wireframe_action, &QAction::triggered, this, [this]() {
        for (auto item : m_selected_items) {
            // Solid wireframe and wireframe cannot both be active, uncheck the other
            item->setSolidWireframe(false);
            m_solidwireframe_action->setChecked(false);
            item->setWireframe(m_wireframe_action->isChecked());
        }
    });

    connect(m_solidwireframe_action, &QAction::triggered, this, [this]() {
        for (auto item : m_selected_items) {
            // Solid wireframe and wireframe cannot both be active, uncheck the other
            item->setWireframe(false);
            m_wireframe_action->setChecked(false);
            item->setSolidWireframe(m_solidwireframe_action->isChecked());
        }
    });
}

void RightClickMenu::showInfoDialog() {
    if (m_selected_items.size() != 1) return;

    QSharedPointer<PartMetaItem> item = m_selected_items.first();
    if (item.isNull() || item->part().isNull() || item->graphicsPart().isNull()) return;

    QSharedPointer<Part> part                = item->part();
    QSharedPointer<PartObject> graphics_part = item->graphicsPart();
    const QString source_path                = sourceFilePath(part);

    const QVector3D current_dimensions = graphics_part->maximum() - graphics_part->minimum();
    QStringList lines;
    lines << QString("Name: %1").arg(part->name());
    lines << QString("File type: %1").arg(fileTypeText(source_path));
    lines << QString("Mesh role: %1").arg(meshTypeText(item->meshType()));
    lines << QString("Triangles: %1").arg(QLocale().toString(triangleCount(part)));
    lines << QString("Current dimensions: %1")
                 .arg(dimensionsText(std::fabs(current_dimensions.x()) * Constants::OpenGL::kViewToObject,
                                     std::fabs(current_dimensions.y()) * Constants::OpenGL::kViewToObject,
                                     std::fabs(current_dimensions.z()) * Constants::OpenGL::kViewToObject));

    Distance3D original_dimensions;
    if (originalMeshDimensions(part, original_dimensions)) {
        lines << QString("Original mesh dimensions: %1")
                     .arg(dimensionsText(original_dimensions.x(), original_dimensions.y(), original_dimensions.z()));
    }

    lines
        << QString("Source: %1").arg(source_path.isEmpty() ? "Generated part" : QDir::toNativeSeparators(source_path));

    QMessageBox::information(this, "Object Info", lines.join("\n"));
}

void RightClickMenu::show(const QPointF& pos, QList<QSharedPointer<PartMetaItem>> items) {
    m_selected_items = items;
    this->disableActions();
    this->updateParentActions();
    this->updateBooleanActions();

    // Must be updated each time a right click occurs in case you switch from one object to another
    // suppress signals since nothing has actually changed
    if (!items.empty()) {
        m_transparency_slider->blockSignals(true);
        m_transparency_slider->setValue(255 - items.at(0)->transparency());
        m_transparency_slider->blockSignals(false);
    }

    this->exec(pos.toPoint());
}

void RightClickMenu::updateParentActions() {
    m_parent_menu->clear();
    if (m_selected_items.isEmpty()) {
        m_parent_menu->setEnabled(false);
        return;
    }

    auto candidates = m_selected_items.first()->model()->items();
    std::sort(candidates.begin(), candidates.end(), [](const auto& left, const auto& right) {
        return left->part()->name().localeAwareCompare(right->part()->name()) < 0;
    });
    for (const auto& candidate : candidates) {
        bool valid = true;
        for (auto ancestor = candidate; !ancestor.isNull(); ancestor = ancestor->parent()) {
            if (m_selected_items.contains(ancestor)) {
                valid = false;
                break;
            }
        }
        if (!valid) continue;

        auto* action = m_parent_menu->addAction(candidate->part()->name());
        action->setToolTip(QString("Assign %1 as the parent while keeping the selected objects in place.")
                               .arg(candidate->part()->name()));
        connect(action, &QAction::triggered, this, [this, candidate]() {
            if (!m_selected_items.isEmpty())
                m_selected_items.first()->model()->reparentItems(m_selected_items, candidate);
        });
    }
    m_parent_menu->setEnabled(!m_parent_menu->actions().isEmpty());
}

void RightClickMenu::updateBooleanActions() {
    m_subtract_menu->clear();
    QString reason;
    if (m_selected_items.size() < 2) reason = "Select at least two models for boolean operations";
    for (const auto& item : m_selected_items) {
        if (!reason.isEmpty()) break;
        if (!item->part()->rootMesh()->isClosed())
            reason = item->part()->name() + ": boolean operations require a closed solid";
        else if (item->meshType() != MeshType::kBuild && item->meshType() != MeshType::kReference)
            reason = item->part()->name() + ": switch to Build or Reference for boolean operations";
        else if (!item->part()->subMeshes().isEmpty())
            reason = item->part()->name() + ": boolean operations do not support submeshes";
    }
    const bool enabled = reason.isEmpty();
    static_cast<QLabel*>(static_cast<QWidgetAction*>(m_boolean_status_action)->defaultWidget())->setText(reason);
    m_boolean_status_action->setVisible(!enabled);
    m_union_action->setEnabled(enabled);
    m_subtract_menu->setEnabled(enabled);
    if (!enabled) return;

    for (const auto& target : m_selected_items) {
        auto* action = m_subtract_menu->addAction(target->part()->name());
        action->setToolTip(QString("Keep %1 minus the other selected models; retain originals as references.")
                               .arg(target->part()->name()));
        connect(action, &QAction::triggered, this,
                [this, target]() { runBoolean(MeshBoolean::Operation::kDifference, target); });
    }
}

void RightClickMenu::runBoolean(MeshBoolean::Operation operation, QSharedPointer<PartMetaItem> target) {
    const auto model = target->model();
    QString error;
    const auto input = model->prepareBooleanItems(m_selected_items, target, &error);
    if (!input.meshes.isEmpty()) {
        BooleanOperationDialog dialog(parentWidget() ? parentWidget()->window() : nullptr);
        auto mesh = dialog.compute(input.meshes, operation, &error);
        if (!mesh.isNull()) model->finishBooleanItems(input, operation, mesh, &error);
    }
    if (!error.isEmpty())
        QMessageBox::warning(this, operation == MeshBoolean::Operation::kUnion ? "Union Models" : "Subtract Models",
                             error);
}

void RightClickMenu::disableActions() {
    bool can_detach  = false;
    bool can_enable  = false;
    bool can_disable = false;
    for (const auto& item : m_selected_items) {
        can_detach |= !item->parent().isNull();
        if (item->meshType() == MeshType::kClipping || item->meshType() == MeshType::kSettings) {
            can_enable |= !item->part()->modifierEnabled();
            can_disable |= item->part()->modifierEnabled();
        }
    }
    m_detach_action->setEnabled(can_detach);
    m_enable_modifier_action->setEnabled(can_enable);
    m_disable_modifier_action->setEnabled(can_disable);
    m_delete_keep_children_action->setEnabled(!m_selected_items.isEmpty());
    m_switch_to_reference_action->setEnabled(!m_selected_items.isEmpty());
    m_show_model_action->setEnabled(!m_selected_items.isEmpty());
    m_show_model_action->setChecked(!m_selected_items.isEmpty() && m_selected_items.first()->isVisible());

    if (!m_selected_items.empty()) {
        bool enable_all   = false;
        MeshType all_type = m_selected_items.at(0)->meshType();
        for (auto item : m_selected_items) {
            if (all_type != item->meshType()) {
                enable_all = true;
                break;
            }
        }

        if (enable_all) {
            m_switch_to_build_action->setDisabled(false);
            m_switch_to_clipper_action->setDisabled(false);
            m_switch_to_setting_action->setDisabled(false);
        }
        else {
            switch (all_type) {
                case (kSupport):
                case (kBuild):
                    m_switch_to_build_action->setDisabled(true);
                    m_switch_to_clipper_action->setDisabled(false);
                    m_switch_to_setting_action->setDisabled(false);
                    break;
                case (kClipping):
                    m_switch_to_build_action->setDisabled(false);
                    m_switch_to_clipper_action->setDisabled(true);
                    m_switch_to_setting_action->setDisabled(false);
                    break;
                case (kSettings):
                    m_switch_to_build_action->setDisabled(false);
                    m_switch_to_clipper_action->setDisabled(false);
                    m_switch_to_setting_action->setDisabled(true);
                    break;
                case (kReference):
                    m_switch_to_build_action->setDisabled(false);
                    m_switch_to_clipper_action->setDisabled(false);
                    m_switch_to_setting_action->setDisabled(false);
                    m_switch_to_reference_action->setDisabled(true);
                    break;
            }
        }

        m_info_action->setDisabled(m_selected_items.size() != 1);
        m_reset_transformation_action->setDisabled(false);
        m_reload_part_action->setDisabled(false);
        m_delete_part_action->setDisabled(false);
        m_transparency_menu->setDisabled(false);
        m_wireframe_action->setDisabled(false);
        m_solidwireframe_action->setDisabled(false);

        if (m_selected_items.size() == 1) {
            m_set_instances_action->setDisabled(false);
            m_rename_part_action->setDisabled(false);
            m_replace_part_action->setDisabled(false);
        }
        else {
            m_set_instances_action->setDisabled(true);
            m_rename_part_action->setDisabled(true);
            m_replace_part_action->setDisabled(true);
        }
    }
    else {
        // Disable all part options
        m_info_action->setDisabled(true);
        m_switch_to_build_action->setDisabled(true);
        m_switch_to_clipper_action->setDisabled(true);
        m_switch_to_setting_action->setDisabled(true);
        m_set_instances_action->setDisabled(true);
        m_reset_transformation_action->setDisabled(true);
        m_rename_part_action->setDisabled(true);
        m_replace_part_action->setDisabled(true);
        m_reload_part_action->setDisabled(true);
        m_delete_part_action->setDisabled(true);
        m_transparency_menu->setDisabled(true);
        m_wireframe_action->setDisabled(true);
        m_solidwireframe_action->setDisabled(true);
    }
}
}  // namespace ORNL
