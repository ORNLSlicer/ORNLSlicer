#include <QCoreApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cmath>
#include <cstdlib>

#include "geometry/mesh/closed_mesh.h"
#include "geometry/mesh/mesh_factory.h"
#include "managers/session_manager.h"
#include "managers/settings/settings_manager.h"
#include "slicing/preprocessor.h"
#include "test_utils.h"
#include "threading/mesh_loader.h"
#include "threading/slicers/planar_slicer.h"
#include "utilities/constants.h"
#include "widgets/part_widget/model/part_meta_item.h"

namespace {
class TestPlanarSlicer : public ORNL::PlanarSlicer {
   public:
    using PlanarSlicer::PlanarSlicer;
    using PlanarSlicer::preProcess;

    QString header() {
        setMaxSteps(0);
        writeGCodeSetup();
        return m_layer_export_header;
    }
};

QSharedPointer<ORNL::Part> box(const QString& name, ORNL::MeshType type) {
    auto mesh = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(10000, 10000, 10000));
    mesh->setName(name);
    mesh->setType(type);
    auto part = QSharedPointer<ORNL::Part>::create(mesh, QString(), type);
    ORNL::CSM->addPart(part, false);
    return part;
}
}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    Q_INIT_RESOURCE(configs);
    QTemporaryDir temporary;
    if (!ORNL::Testing::expect(temporary.isValid(), "Could not create reference geometry test storage."))
        return EXIT_FAILURE;
    bool passed       = true;
    const auto expect = [&](bool condition, const char* message) {
        passed &= ORNL::Testing::expect(condition, message);
    };
    auto settings = ORNL::GSM->getGlobal();
    settings->setSetting(ORNL::PRS::MachineSetup::kSyntax, static_cast<int>(ORNL::GcodeSyntax::kMarlin));
    settings->setSetting(ORNL::PRS::GCode::kEnableBoundingBox, 1);
    settings->setSetting(ORNL::PS::Layer::kLayerHeight, 2000.0);
    settings->setSetting(ORNL::PS::Layer::kEnableVariableLayerHeight, false);
    settings->setSetting(ORNL::PS::SpecialModes::kEnableOversize, false);
    settings->setSetting(ORNL::PS::Support::kEnable, false);
    settings->setSetting(ORNL::PS::Skin::kEnable, false);
    settings->setSetting(ORNL::PS::LaserScanner::kLaserScanner, false);
    settings->setSetting(ORNL::PS::ThermalScanner::kThermalScanner, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kRaftEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kBrimEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kSkirtEnable, false);

    auto build        = box("Build", ORNL::MeshType::kBuild);
    const auto header = [&]() {
        TestPlanarSlicer slicer(temporary.filePath("header.gcode"));
        return slicer.header();
    };
    const QString original_header = header();
    expect(original_header.contains("BOUNDING BOX"), "The bounds regression must exercise generated bounds.");
    TestPlanarSlicer slicer(temporary.filePath("slice.gcode"));
    slicer.preProcess();
    expect(build->countStepPairs() > 0, "The build fixture must generate sliced layers.");
    const auto original_geometry = build->steps(ORNL::StepType::kLayer).first()->getGeometry();

    auto reference = box("Mold", ORNL::MeshType::kReference);
    QMatrix4x4 transform;
    transform.translate(100000, -200000, 300000);
    transform.rotate(25, 0, 0, 1);
    transform.scale(2, 3, 4);
    reference->setTransformation(transform);
    auto item = QSharedPointer<ORNL::PartMetaItem>::create(reference);
    item->setVisible(false);
    expect(!reference->isVisible() && item->meshType() == ORNL::MeshType::kReference,
           "Reference visibility must be independent of its mesh role.");
    const auto parts = ORNL::Preprocessor().getParts();
    expect(parts.build_parts == QVector<QSharedPointer<ORNL::Part>> {build} && parts.clipping_parts.isEmpty() &&
               parts.settings_parts.isEmpty(),
           "Reference geometry must not enter the build or modifier slicing groups.");
    slicer.preProcess();
    expect(reference->countStepPairs() == 0 &&
               build->steps(ORNL::StepType::kLayer).first()->getGeometry() == original_geometry,
           "A transformed hidden mold must generate no layers and must not change build geometry.");
    expect(header() == original_header, "Reference geometry must not enlarge machine setup bounds.");
    item->setVisible(true);
    expect(header() == original_header, "Showing reference geometry must not change machine setup bounds.");
    item->setMeshType(ORNL::MeshType::kBuild);
    expect(header() != original_header, "The bounds fixture must detect the same model when made printable.");
    item->setMeshType(ORNL::MeshType::kReference);
    item->setVisible(false);

    auto build_item = QSharedPointer<ORNL::PartMetaItem>::create(build);
    build_item->setMeshType(ORNL::MeshType::kReference);
    expect(build->countStepPairs() == 0 && build->rootMesh()->type() == ORNL::MeshType::kReference &&
               !ORNL::CSM->isBuildMode(),
           "Converting a previously sliced model to reference must discard its cached toolpaths.");

    const auto saved = ORNL::CSM->partsJson();
    ORNL::CSM->clearParts();
    expect(ORNL::CSM->loadPartsJson(saved), "Reference geometry session data must reload.");
    auto restored = ORNL::CSM->parts().value("Mold");
    expect(!restored.isNull() && restored->getMeshType() == ORNL::MeshType::kReference &&
               restored->rootMesh()->type() == ORNL::MeshType::kReference && !restored->isVisible() &&
               restored->rootMesh()->transformation() == transform,
           "Project reload must preserve reference role, visibility, rotation, scale, and position.");
    if (!restored.isNull()) {
        auto copy = QSharedPointer<ORNL::Part>::create(restored);
        expect(copy->getMeshType() == ORNL::MeshType::kReference && !copy->isVisible(),
               "Duplicating reference geometry must preserve its role and visibility.");
    }
    auto legacy = saved;
    for (auto& entry : legacy[ORNL::Constants::Settings::Session::kParts])
        entry.erase(ORNL::Constants::Settings::Session::kVisible);
    ORNL::CSM->clearParts();
    expect(ORNL::CSM->loadPartsJson(legacy) && ORNL::CSM->parts().value("Mold")->isVisible(),
           "Projects saved before per-model visibility must load with visible models.");

    QByteArray obj      = "v 0 0 0\nv 10 0 0\nv 0 10 0\nv 0 0 10\nf 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n";
    const auto imported = ORNL::MeshLoader::LoadMeshes("mold.obj", ORNL::MeshType::kReference, QMatrix4x4(),
                                                       ORNL::Distance(ORNL::mm), obj.data(), obj.size());
    expect(imported.size() == 1 && imported.first().mesh->type() == ORNL::MeshType::kReference &&
               imported.first().mesh->isClosed(),
           "The normal CAD model importer must accept closed reference geometry.");
    ORNL::CSM->clearParts();
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
