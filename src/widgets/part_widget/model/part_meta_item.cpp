#include "widgets/part_widget/model/part_meta_item.h"

#include <GL/gl.h>

#include <tuple>

#include <qlist.h>
#include <qobject.h>
#include <qquaternion.h>
#include <qsharedpointer.h>
#include <qtmetamacros.h>
#include <qtypes.h>
#include <qvectornd.h>

#include "managers/session_manager.h"
#include "utilities/constants.h"
#include "utilities/enums.h"
#include "utilities/mathutils.h"
#include "widgets/part_widget/model/part_meta_model.h"

namespace ORNL {

PartMetaItem::PartMetaItem(QSharedPointer<Part> p) {
    m_part = p;

    m_selected     = false;
    m_transparency = 255;

    m_type = m_part->rootMesh()->type();

    auto unit = m_part->rootMesh()->unit().toString();
    if (unit == Constants::Units::kMm)
        m_scale_unit_index = 0;
    else if (unit == Constants::Units::kCm)
        m_scale_unit_index = 1;
    else if (unit == Constants::Units::kM)
        m_scale_unit_index = 2;
    else if (unit == Constants::Units::kInch)
        m_scale_unit_index = 3;
    else if (unit == Constants::Units::kFeet)
        m_scale_unit_index = 4;
    else  // If it is any other unit default to mm
        m_scale_unit_index = 0;

    m_transformation = m_part->rootMesh()->transformation();

    QVector3D orginal_translation, original_scale;
    QQuaternion orginal_rotation;
    std::tie(orginal_translation, orginal_rotation, original_scale) =
        MathUtils::decomposeTransformMatrix(m_transformation);
    orginal_translation *= Constants::OpenGL::kObjectToView;
    m_original_transformation =
        MathUtils::composeTransformMatrix(orginal_translation, orginal_rotation, original_scale);
    m_aligned_transformation = m_original_transformation;

    std::tie(m_translation, m_rotation, m_scale) = MathUtils::decomposeTransformMatrix(m_transformation);

    emit modified(PartMetaUpdateType::kAddUpdate);
}

void PartMetaItem::renamePart(QString new_name) {
    CSM->renamePart(m_part, new_name);
    emit modified(PartMetaUpdateType::kNameUpdate);
}

void PartMetaItem::replaceInModel(QString filename) {
    m_model->replaceItem(this->sharedFromThis(), filename);
}

void PartMetaItem::reloadInModel() {
    m_model->reloadItem(this->sharedFromThis());
}

void PartMetaItem::removeFromModel() {
    m_model->deleteItems({this->sharedFromThis()}, true);
}

void PartMetaItem::setSelected(bool toggle) {
    m_selected = toggle;
    emit modified(PartMetaUpdateType::kSelectionUpdate);
}

bool PartMetaItem::isSelected() {
    return m_selected;
}

void PartMetaItem::setMeshType(MeshType mt) {
    m_part->setMeshType(mt);
    m_part->rootMesh()->setType(mt);
    if (mt == MeshType::kReference) m_part->clearSteps();
    m_type = mt;

    emit modified(PartMetaUpdateType::kVisualUpdate);
}

MeshType PartMetaItem::meshType() {
    return m_type;
}

void PartMetaItem::setVisible(bool visible) {
    m_part->setVisible(visible);
    emit modified(PartMetaUpdateType::kVisualUpdate);
}

bool PartMetaItem::isVisible() const {
    return m_part->isVisible();
}

void PartMetaItem::setTransparency(uint val) {
    m_transparency = val;
    emit modified(PartMetaUpdateType::kVisualUpdate);
}

uint PartMetaItem::transparency() {
    return m_transparency;
}

void PartMetaItem::setWireframe(bool show) {
    m_render_mode    = (show) ? GL_LINES : GL_TRIANGLES;
    m_wireframe_mode = show;
    emit modified(PartMetaUpdateType::kVisualUpdate);
}

void PartMetaItem::setSolidWireframe(bool show) {
    m_solid_wireframe_mode = show;

    emit modified(PartMetaUpdateType::kVisualUpdate);
}

bool PartMetaItem::wireframeMode() {
    return m_wireframe_mode;
}

ushort PartMetaItem::renderMode() {
    return m_render_mode;
}

bool PartMetaItem::solidWireframeMode() {
    return m_solid_wireframe_mode;
}

void PartMetaItem::setTranslation(QVector3D t) {
    m_translation          = t;
    m_transformation(0, 3) = t.x();
    m_transformation(1, 3) = t.y();
    m_transformation(2, 3) = t.z();

    emit modified(PartMetaUpdateType::kTransformUpdate);
}

QVector3D PartMetaItem::translation() {
    return m_translation;
}

void PartMetaItem::setRotation(QQuaternion r, bool current_rotation) {
    if (m_rotation == r) return;

    const bool has_parenting = !m_parent.isNull() || !m_children.isEmpty();

    // Parent/child groups need to keep rotation in the live transform so child graphics objects
    // can inherit the motion correctly. Baking rotation into the mesh resets the parent transform
    // and breaks the hierarchy relationship for settings meshes.
    if (current_rotation || has_parenting) {
        m_rotation       = r;
        m_transformation = MathUtils::composeTransformMatrix(m_translation, m_rotation, m_scale);
        emit modified(PartMetaUpdateType::kTransformUpdate);
        return;
    }

    QVector3D translation = m_translation;
    setTranslation(QVector3D(0, 0, 0));

    m_rotation       = r;
    m_transformation = MathUtils::composeTransformMatrix(m_translation, m_rotation, m_scale);
    emit modified(PartMetaUpdateType::kTransformUpdate);

    m_scale          = QVector3D(1, 1, 1);
    m_rotation       = QQuaternion(1, 0, 0, 0);
    m_translation    = translation;
    m_transformation = MathUtils::composeTransformMatrix(m_translation, m_rotation, m_scale);
    m_part->rootMesh()->alignAxis(m_transformation);

    m_graphics_part->setTransformation(m_transformation);
    emit modified(PartMetaUpdateType::kReloadUpdate);
}

QQuaternion PartMetaItem::rotation() {
    return m_rotation;
}

void PartMetaItem::setScale(QVector3D s) {
    m_scale          = s;
    m_transformation = MathUtils::composeTransformMatrix(m_translation, m_rotation, m_scale);

    emit modified(PartMetaUpdateType::kTransformUpdate);
}

QVector3D PartMetaItem::scale() {
    return m_scale;
}

void PartMetaItem::setTransformation(QMatrix4x4 m) {
    m_transformation                             = m;
    std::tie(m_translation, m_rotation, m_scale) = MathUtils::decomposeTransformMatrix(m_transformation);

    emit modified(PartMetaUpdateType::kTransformUpdate);
}

QMatrix4x4 PartMetaItem::transformation() {
    return m_transformation;
}

void PartMetaItem::resetTransformation() {
    m_transformation                             = m_original_transformation;
    std::tie(m_translation, m_rotation, m_scale) = MathUtils::decomposeTransformMatrix(m_transformation);

    m_part->rootMesh()->resetAlignedAxis(m_transformation);
    m_graphics_part->setTransformation(m_transformation);

    emit modified(PartMetaUpdateType::kReloadUpdate);
}

void PartMetaItem::setOriginalTransformation(QMatrix4x4 m) {
    m_aligned_transformation = m;
}

void PartMetaItem::adoptChild(QSharedPointer<PartMetaItem> c) {
    if (!c.isNull()) c->setParent(this->sharedFromThis());
}

QList<QSharedPointer<PartMetaItem>> PartMetaItem::children() {
    return m_children;
}

void PartMetaItem::orphanChild(QSharedPointer<PartMetaItem> c) {
    if (!c.isNull() && c->parent().get() == this) c->setParent(nullptr);
}

void PartMetaItem::setParent(QSharedPointer<PartMetaItem> p) {
    if (m_parent == p) return;
    for (auto ancestor = p; !ancestor.isNull(); ancestor = ancestor->parent()) {
        if (ancestor.get() == this) return;
    }
    auto old_parent = m_parent;
    if (!old_parent.isNull()) old_parent->m_children.removeAll(this->sharedFromThis());
    m_parent = p;
    if (!p.isNull() && !p->m_children.contains(this->sharedFromThis())) p->m_children.append(this->sharedFromThis());

    auto part_parent = m_part->parent();
    auto new_parent  = p.isNull() ? nullptr : p->part();
    if (part_parent != new_parent) {
        if (!part_parent.isNull()) part_parent->orphanChild(m_part);
        if (!new_parent.isNull()) new_parent->adoptChild(m_part);
    }

    emit modified(PartMetaUpdateType::kParentingUpdate);
    if (!old_parent.isNull()) emit old_parent->modified(PartMetaUpdateType::kParentingUpdate);
    if (!p.isNull()) emit p->modified(PartMetaUpdateType::kParentingUpdate);
}

QSharedPointer<PartMetaModel> PartMetaItem::model() {
    return m_model;
}

QSharedPointer<PartMetaItem> PartMetaItem::parent() {
    return m_parent;
}

void PartMetaItem::setGraphicsPart(QSharedPointer<PartObject> gop) {
    m_graphics_part = gop;
}

QSharedPointer<PartObject> PartMetaItem::graphicsPart() {
    return m_graphics_part;
}

void PartMetaItem::setScaleUnitIndex(uint idx) {
    m_scale_unit_index = idx;

    emit modified(PartMetaUpdateType::kTransformUpdate);
}

uint PartMetaItem::scaleUnitIndex() {
    return m_scale_unit_index;
}

QSharedPointer<Part> PartMetaItem::part() {
    return m_part;
}

int PartMetaItem::instanceCount() {
    if (m_model.isNull()) return 1;

    return m_model->instanceCount(this->sharedFromThis());
}

void PartMetaItem::setInstanceCount(int count) {
    if (m_model.isNull()) return;

    m_model->setInstanceCount(this->sharedFromThis(), count);
}

void PartMetaItem::setModel(QSharedPointer<PartMetaModel> m) {
    m_model = m;
}
}  // namespace ORNL
