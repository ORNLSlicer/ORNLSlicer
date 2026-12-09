#include <QCoreApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUndoStack>
#include <cmath>
#include <cstdlib>

#include "geometry/mesh/mesh_factory.h"
#include "managers/session_manager.h"
#include "managers/settings/settings_manager.h"
#include "test_utils.h"
#include "threading/session_loader.h"
#include "threading/slicers/planar_slicer.h"
#include "utilities/constants.h"
#include "widgets/part_widget/model/part_meta_model.h"

namespace {
using Item = QSharedPointer<ORNL::PartMetaItem>;

class TestPlanarSlicer : public ORNL::PlanarSlicer {
   public:
    using PlanarSlicer::PlanarSlicer;
    using PlanarSlicer::preProcess;
    using PlanarSlicer::writeGCodeFile;
};

struct Scene {
    QUndoStack undo;
    QSharedPointer<ORNL::PartMetaModel> model = QSharedPointer<ORNL::PartMetaModel>::create();

    Scene() {
        model->setUndoStack(&undo);
    }
    ~Scene() {
        model->clearItems();
        ORNL::CSM->clearParts();
    }

    Item add(const QString& name, ORNL::MeshType type, QVector3D dimensions, QVector3D translation = {}) {
        auto mesh = QSharedPointer<ORNL::ClosedMesh>::create(
            ORNL::MeshFactory::CreateBoxMesh(dimensions.x(), dimensions.y(), dimensions.z()));
        mesh->setName(name);
        mesh->setType(type);
        auto part = QSharedPointer<ORNL::Part>::create(mesh, QString(), type);
        ORNL::CSM->addPart(part, false);
        auto item = model->newItem(part);
        QMatrix4x4 transform;
        transform.translate(translation * ORNL::Constants::OpenGL::kObjectToView);
        item->setTransformation(transform);
        return item;
    }
};

bool successfulOperation(const QString& path) {
    Scene scene;
    auto parent = scene.add("parent", ORNL::MeshType::kReference, {1000, 1000, 1000});
    auto target = scene.add("blank", ORNL::MeshType::kBuild, {10000, 10000, 10000}, {-20000, 3000, 7000});
    auto cutter = scene.add("mold", ORNL::MeshType::kReference, {10000, 12000, 12000}, {-15000, 2000, 6000});
    parent->adoptChild(target);
    target->part()->getSb()->setSetting(ORNL::PS::Infill::kEnable, false);
    target->part()->createSettingsRange(1, 2);
    target->setSelected(true);
    cutter->setSelected(true);
    const auto target_pose        = target->transformation();
    const auto cutter_pose        = cutter->transformation();
    const auto original_mesh_pose = target->part()->rootMesh()->transformation();
    QString error;
    auto result =
        scene.model->booleanItems({cutter, target}, target, ORNL::MeshBoolean::Operation::kDifference, &error);
    bool passed =
        ORNL::Testing::expect(!result.isNull() && error.isEmpty(), "A selected child must support subtraction.");
    if (result.isNull()) return false;
    auto mesh = result->part()->rootMesh().dynamicCast<ORNL::ClosedMesh>();
    passed &= ORNL::Testing::expect(
        ORNL::Testing::near(mesh->volume()() / 1e9, 500, 0.001) &&
            ORNL::Testing::near3DPoint(mesh->min(), -20000, 3000, 7000, 0.01) &&
            ORNL::Testing::near3DPoint(mesh->max(), -15000, 13000, 17000, 0.01),
        "Subtraction must use the explicit target and unsynchronized world transforms from the view.");
    passed &= ORNL::Testing::expect(
        target->meshType() == ORNL::MeshType::kReference && cutter->meshType() == ORNL::MeshType::kReference &&
            result->meshType() == ORNL::MeshType::kBuild && result->isSelected() && !target->isSelected() &&
            !cutter->isSelected() && target->parent() == parent && result->parent().isNull() &&
            target->transformation() == target_pose && cutter->transformation() == cutter_pose &&
            target->part()->rootMesh()->transformation() == original_mesh_pose &&
            !result->part()->getSb()->setting<bool>(ORNL::PS::Infill::kEnable) &&
            result->part()->getSettingsRanges().size() == 1,
        "A result must retain target settings, preserve sources and hierarchy, and replace source build roles with "
        "references.");
    scene.undo.undo();
    passed &= ORNL::Testing::expect(
        scene.model->items().size() == 3 && ORNL::CSM->parts().size() == 3 &&
            target->meshType() == ORNL::MeshType::kBuild && cutter->meshType() == ORNL::MeshType::kReference &&
            target->isSelected() && cutter->isSelected() && target->parent() == parent,
        "Undo must remove the result and restore original roles, hierarchy, and selection.");
    scene.undo.redo();
    passed &=
        ORNL::Testing::expect(scene.model->items().contains(result) && result->isSelected() &&
                                  target->meshType() == ORNL::MeshType::kReference &&
                                  target->transformation() == target_pose && cutter->transformation() == cutter_pose,
                              "Redo must restore the prepared result without changing source transforms.");

    // Bake alignment, then keep a live rotation/translation, to catch serializing aligned vertices twice.
    QMatrix4x4 aligned;
    aligned.rotate(90, 0, 0, 1);
    mesh->setTransformation(aligned);
    QMatrix4x4 pose;
    pose.translate(-25000, 14000, 7000);
    mesh->alignAxis(pose);
    mesh->setTransformation(pose);
    const auto expected_min      = mesh->min();
    const auto expected_max      = mesh->max();
    const auto expected_vertices = mesh->vertices();
    const auto expected_faces    = mesh->faces();
    const QString name           = result->part()->name();
    ORNL::SessionLoader saver(path, true);
    saver.run();
    scene.model->clearItems();
    ORNL::CSM->clearParts();
    ORNL::SessionLoader loader(path, false);
    loader.run();
    auto loaded_part = ORNL::CSM->getPart(name);
    passed &= ORNL::Testing::expect(!loaded_part.isNull(), "Boolean results must survive project save and load.");
    if (loaded_part.isNull()) return false;
    auto loaded = loaded_part->rootMesh().dynamicCast<ORNL::ClosedMesh>();
    passed &= ORNL::Testing::expect(ORNL::Testing::near(loaded->volume()() / 1e9, 500, 0.001),
                                    "Roundtrip must preserve Boolean solid volume.");
    passed &= ORNL::Testing::expect(
        ORNL::Testing::near3DPoint(loaded->min(), expected_min.x(), expected_min.y(), expected_min.z(), 0.01) &&
            ORNL::Testing::near3DPoint(loaded->max(), expected_max.x(), expected_max.y(), expected_max.z(), 0.01),
        "Roundtrip must preserve Boolean world bounds after baked alignment.");
    passed &= ORNL::Testing::expect(ORNL::CSM->getPart("blank")->getMeshType() == ORNL::MeshType::kReference &&
                                        ORNL::CSM->getPart("blank")->parent()->name() == "parent",
                                    "Roundtrip must preserve source roles and hierarchy.");
    // Reconstruction can renumber vertices and rotate face indices; compare oriented world triangles.
    const auto actual_vertices = loaded->vertices();
    const auto actual_faces    = loaded->faces();
    bool same_geometry =
        actual_vertices.size() == expected_vertices.size() && actual_faces.size() == expected_faces.size();
    QVector<bool> matched(expected_faces.size(), false);
    for (qsizetype i = 0; same_geometry && i < actual_faces.size(); ++i) {
        bool found = false;
        for (qsizetype j = 0; !found && j < expected_faces.size(); ++j) {
            if (matched[j]) continue;
            for (int offset = 0; !found && offset < 3; ++offset) {
                bool same_triangle = true;
                for (int vertex = 0; vertex < 3; ++vertex) {
                    const auto actual = actual_vertices[actual_faces[i].vertex_index[vertex]].location;
                    const auto expected =
                        expected_vertices[expected_faces[j].vertex_index[(vertex + offset) % 3]].location;
                    same_triangle &= (actual - expected).length() <= 0.01f;
                }
                if (same_triangle) found = matched[j] = true;
            }
        }
        same_geometry = found;
    }
    passed &=
        ORNL::Testing::expect(same_geometry, "Roundtrip must preserve every Boolean world triangle and its winding.");
    TestPlanarSlicer slicer(path + ".gcode");
    slicer.preProcess();
    const auto layers = loaded_part->steps(ORNL::StepType::kLayer);
    auto geometry     = layers.isEmpty() ? ORNL::PolygonList() : layers.first()->getGeometry();
    passed &= ORNL::Testing::expect(
        !layers.isEmpty() && ORNL::Testing::near(std::fabs(geometry.netArea()()) / 1e6, 50, 0.001),
        "A reloaded Boolean result must slice its computed solid with the expected area.");
    return passed;
}

bool failuresAreAtomic() {
    Scene scene;
    auto target    = scene.add("target", ORNL::MeshType::kBuild, {10000, 10000, 10000});
    auto container = scene.add("container", ORNL::MeshType::kBuild, {12000, 12000, 12000}, {-1000, -1000, -1000});
    target->setSelected(true);
    QString error;
    auto result =
        scene.model->booleanItems({target, container}, target, ORNL::MeshBoolean::Operation::kDifference, &error);
    bool passed = ORNL::Testing::expect(
        result.isNull() && !error.isEmpty() && scene.undo.count() == 0 && scene.model->items().size() == 2 &&
            target->isSelected() && target->meshType() == ORNL::MeshType::kBuild &&
            container->meshType() == ORNL::MeshType::kBuild,
        "Empty results must leave scene roles, selection, objects, and undo history untouched.");
    target->part()->appendSubMesh(
        QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(1000, 1000, 1000)));
    result = scene.model->booleanItems({target, container}, target, ORNL::MeshBoolean::Operation::kUnion, &error);
    passed &=
        ORNL::Testing::expect(result.isNull() && error.contains("submeshes") && scene.undo.count() == 0,
                              "Models with submeshes must fail explicitly rather than silently dropping geometry.");
    target->part()->clearSubMeshes();
    const auto prepared           = scene.model->prepareBooleanItems({target, container}, target, &error);
    const auto original_transform = target->transformation();
    target->setTranslation({1, 2, 3});
    result = scene.model->finishBooleanItems(
        prepared, ORNL::MeshBoolean::Operation::kUnion,
        QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(1000, 1000, 1000)), &error);
    passed &=
        ORNL::Testing::expect(result.isNull() && error.contains("changed") && scene.undo.count() == 0 &&
                                  scene.model->items().size() == 2 && target->meshType() == ORNL::MeshType::kBuild,
                              "A worker result must not be applied after its source geometry or pose changes.");
    target->setTransformation(original_transform);
    scene.model->setUndoStack(nullptr);
    result = scene.model->booleanItems({target, container}, target, ORNL::MeshBoolean::Operation::kUnion, &error);
    passed &= ORNL::Testing::expect(!result.isNull() && target->meshType() == ORNL::MeshType::kReference &&
                                        container->meshType() == ORNL::MeshType::kReference,
                                    "Programmatic models without an undo stack must create Boolean results.");
    return passed;
}

bool referenceConversionDropsCachedLayers(const QString& path) {
    Scene scene;
    auto target = scene.add("previously-built", ORNL::MeshType::kBuild, {10000, 10000, 10000});
    TestPlanarSlicer slicer(path);
    int written_layers = 0;
    QObject::connect(
        &slicer, &ORNL::AbstractSlicingThread::statusUpdate, &slicer,
        [&](ORNL::StatusUpdateStepType type, int) {
            if (type == ORNL::StatusUpdateStepType::kGcodeGeneraton) ++written_layers;
        },
        Qt::DirectConnection);
    slicer.preProcess();
    bool passed = ORNL::Testing::expect(slicer.writeGCodeFile() && written_layers > 0,
                                        "The cache regression must first populate and write global layers.");
    target->setMeshType(ORNL::MeshType::kReference);
    slicer.setGcodeOutput(path);
    written_layers = 0;
    slicer.preProcess();
    passed &= ORNL::Testing::expect(slicer.writeGCodeFile() && written_layers == 0 && target->part()->steps().isEmpty(),
                                    "Reusing a slicer after reference conversion must discard cached build layers.");
    return passed;
}
}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    Q_INIT_RESOURCE(configs);
    QTemporaryDir temporary;
    if (!temporary.isValid()) return EXIT_FAILURE;
    auto settings = ORNL::GSM->getGlobal();
    settings->setSetting(ORNL::PRS::MachineSetup::kSyntax, static_cast<int>(ORNL::GcodeSyntax::kMarlin));
    settings->setSetting(ORNL::PS::Layer::kLayerHeight, 2000.0);
    settings->setSetting(ORNL::PS::Layer::kEnableVariableLayerHeight, false);
    settings->setSetting(ORNL::PS::Slicing::kSlicePlaneNormalX, 0.0);
    settings->setSetting(ORNL::PS::Slicing::kSlicePlaneNormalY, 0.0);
    settings->setSetting(ORNL::PS::Slicing::kSlicePlaneNormalZ, 1.0);
    settings->setSetting(ORNL::PS::SpecialModes::kEnableOversize, false);
    settings->setSetting(ORNL::PS::Support::kEnable, false);
    settings->setSetting(ORNL::PS::Skin::kEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kRaftEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kBrimEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kSkirtEnable, false);
    bool passed = successfulOperation(temporary.filePath("boolean.s2p"));
    passed &= failuresAreAtomic();
    passed &= referenceConversionDropsCachedLayers(temporary.filePath("cached.gcode"));
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
