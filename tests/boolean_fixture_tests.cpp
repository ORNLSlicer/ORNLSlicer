#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <numbers>
#include <utility>
#include <vector>

#include "geometry/mesh/closed_mesh.h"
#include "managers/preferences_manager.h"
#include "managers/session_manager.h"
#include "managers/settings/settings_manager.h"
#include "step/layer/island/island_base.h"
#include "test_utils.h"
#include "threading/gcode_loader.h"
#include "threading/mesh_loader.h"
#include "threading/session_loader.h"
#include "threading/slicers/planar_slicer.h"
#include "utilities/constants.h"
#include "widgets/part_widget/model/part_meta_model.h"

namespace {
constexpr int kSectors   = 32;
constexpr double kAspect = 0.75;

double areaFactor() {
    return kAspect * kSectors * std::sin(2.0 * std::numbers::pi / kSectors) / 2.0;
}

double expectedVolume() {
    // Integrate the two homothetic polygon frustums, independently of the fixture generator and Boolean code.
    return areaFactor() * (8.0 * (100.0 + 180.0 + 324.0) + 10.0 * (324.0 + 396.0 + 484.0)) / 3.0;
}

double radiusAt(double local_z_mm) {
    return local_z_mm <= 14.0 ? local_z_mm + 4.0 : 18.0 + 0.4 * (local_z_mm - 14.0);
}

ORNL::Polygon expectedContour(double radius) {
    ORNL::Polygon contour;
    for (int index = 0; index < kSectors; ++index) {
        const double angle = 2.0 * std::numbers::pi * index / kSectors;
        // Apply the fixture's 90-degree Z rotation and (-30,45) mm translation analytically.
        contour.append(ORNL::Point(1000.0 * (-30.0 - kAspect * radius * std::sin(angle)),
                                   1000.0 * (45.0 + radius * std::cos(angle)), 0.0));
    }
    return contour;
}

bool closedSphereTopology(const QSharedPointer<ORNL::ClosedMesh>& mesh, const std::string& stage) {
    if (!ORNL::Testing::expect(!mesh.isNull(), stage + ": expected a closed mesh")) return false;
    const auto vertices = mesh->vertices();
    const auto faces    = mesh->faces();
    std::map<std::pair<int, int>, std::pair<int, int>> edges;
    std::vector<std::vector<int>> neighbors(vertices.size());
    for (const auto& face : faces) {
        for (int index : face.vertex_index) {
            if (!ORNL::Testing::expect(index >= 0 && index < vertices.size(), stage + ": invalid triangle index"))
                return false;
        }
        const auto a = vertices[face.vertex_index[0]].location;
        const auto b = vertices[face.vertex_index[1]].location;
        const auto c = vertices[face.vertex_index[2]].location;
        if (!ORNL::Testing::expect(QVector3D::crossProduct(b - a, c - a).lengthSquared() > 0,
                                   stage + ": degenerate triangle"))
            return false;
        for (int index = 0; index < 3; ++index) {
            const int first  = face.vertex_index[index];
            const int second = face.vertex_index[(index + 1) % 3];
            auto& edge       = edges[std::minmax(first, second)];
            ++edge.first;
            edge.second += first < second ? 1 : -1;
            neighbors[first].push_back(second);
            neighbors[second].push_back(first);
        }
    }
    for (const auto& [key, edge] : edges) {
        if (!ORNL::Testing::expect(edge.first == 2 && edge.second == 0,
                                   stage + ": every edge must have two oppositely wound incident faces"))
            return false;
    }
    if (!ORNL::Testing::expect(
            !vertices.isEmpty() && vertices.size() - static_cast<qsizetype>(edges.size()) + faces.size() == 2,
            stage + ": expected genus-zero Euler characteristic"))
        return false;
    std::vector<bool> reached(vertices.size());
    std::vector<int> pending {0};
    reached[0]  = true;
    int visited = 0;
    while (!pending.empty()) {
        const int vertex = pending.back();
        pending.pop_back();
        ++visited;
        for (int neighbor : neighbors[vertex]) {
            if (!reached[neighbor]) {
                reached[neighbor] = true;
                pending.push_back(neighbor);
            }
        }
    }
    return ORNL::Testing::expect(visited == vertices.size() && mesh->volume()() > 0,
                                 stage + ": expected one connected outward-facing solid");
}

bool expectedSolid(const QSharedPointer<ORNL::ClosedMesh>& mesh, const std::string& stage) {
    bool passed = closedSphereTopology(mesh, stage);
    if (mesh.isNull()) return false;
    passed &= ORNL::Testing::expect(ORNL::Testing::near(mesh->volume()() / 1e9, expectedVolume(), 0.05),
                                    stage + ": cavity volume must match the independent frustum integral");
    // Fixtures are rotated 90 degrees around Z and translated (-30,45,7) mm before subtracting.
    passed &= ORNL::Testing::expect(ORNL::Testing::near3DPoint(mesh->min(), -46500, 23000, 13000, 0.05) &&
                                        ORNL::Testing::near3DPoint(mesh->max(), -13500, 67000, 31000, 0.05),
                                    stage + ": cavity bounds must preserve the placed CAD geometry");
    return passed;
}

bool sliceAndCheck(const QString& path, const QSharedPointer<ORNL::Part>& part) {
    ORNL::PlanarSlicer slicer(path);
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    bool completed = false;
    QString error;
    QObject::connect(&slicer, &ORNL::AbstractSlicingThread::sliceComplete, &loop, [&]() {
        completed = true;
        loop.quit();
    });
    QObject::connect(&slicer, &ORNL::AbstractSlicingThread::sliceFailed, &loop, [&](const QString& message) {
        error = message;
        loop.quit();
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
        error = "Timed out waiting for the curved cavity slice";
        slicer.setCancel();
        loop.quit();
    });
    timeout.start(30000);
    QMetaObject::invokeMethod(&slicer, [&]() { slicer.doSlice(); }, Qt::QueuedConnection);
    loop.exec();
    if (!ORNL::Testing::expect(completed && error.isEmpty(), "Curved cavity slicing failed: " + error.toStdString()))
        return false;
    const auto layers = part->steps(ORNL::StepType::kLayer);
    bool passed       = ORNL::Testing::expect(layers.size() == 9, "The 18 mm cavity must produce nine 2 mm layers");
    for (qsizetype index = 0; index < layers.size(); ++index) {
        const double world_z_mm      = layers[index]->getSlicingPlane().point().z() / 1000.0;
        const double radius          = radiusAt(world_z_mm - 7.0);
        auto geometry                = layers[index]->getGeometry();
        const double actual_area     = std::fabs(geometry.netArea()()) / 1e6;
        const double expected_area   = areaFactor() * radius * radius;
        const auto expected_contour  = expectedContour(radius);
        auto difference              = geometry ^ expected_contour;
        const double difference_area = std::fabs(difference.netArea()()) / 1e6;
        int perimeter_paths          = 0;
        int printing_segments        = 0;
        double printing_length       = 0;
        for (const auto& island : layers[index]->getIslands()) {
            for (const auto& region : island->getRegions()) {
                if (region->getRegionType() != ORNL::RegionType::kPerimeter) continue;
                perimeter_paths += region->getPaths().size();
                for (const auto& toolpath : region->getPaths()) {
                    for (const auto& segment : toolpath) {
                        if (!segment->isPrintingSegment()) continue;
                        ++printing_segments;
                        printing_length += segment->length()() / 1000.0;
                    }
                }
            }
        }
        const std::string details =
            QString(
                "Layer %1: plane Z=%2 mm (expected %3), contours=%4, points=%5, "
                "expected polygon points=%6, area=%7 mm^2 (expected %8), symmetric difference=%9 mm^2, "
                "perimeter paths=%10, printing segments=%11, printing length=%12 mm")
                .arg(index + 1)
                .arg(world_z_mm, 0, 'g', 15)
                .arg(14.0 + 2.0 * index, 0, 'g', 15)
                .arg(geometry.size())
                .arg(geometry.isEmpty() ? 0 : geometry.first().size())
                .arg(expected_contour.size())
                .arg(actual_area, 0, 'g', 15)
                .arg(expected_area, 0, 'g', 15)
                .arg(difference_area, 0, 'g', 15)
                .arg(perimeter_paths)
                .arg(printing_segments)
                .arg(printing_length, 0, 'g', 15)
                .toStdString();
        passed &= ORNL::Testing::expect(
            ORNL::Testing::near(world_z_mm, 14.0 + 2.0 * index, 0.0001) && geometry.size() == 1 &&
                expected_contour.size() == kSectors && ORNL::Testing::near(actual_area, expected_area, 0.15) &&
                difference_area <= 0.15,
            "Each curved cavity layer must match the independently placed 32-sector polygon and its area. " + details);
        passed &=
            ORNL::Testing::expect(perimeter_paths > 0 && printing_segments > 0 && printing_length > 1.0,
                                  "Every cavity layer must contain computed perimeter deposition paths. " + details);
    }
    QFile gcode(path);
    int deposition_moves = 0;
    bool finite_motion   = true;
    bool positive_feeds  = true;
    double feedrate      = 0;
    if (gcode.open(QIODevice::ReadOnly)) {
        const QRegularExpression extrusion("(?:^|\\s)E([-+]?\\d+(?:\\.\\d+)?)");
        const QRegularExpression feed("(?:^|\\s)F([-+]?\\d+(?:\\.\\d+)?)");
        const QRegularExpression invalid_number("(?:^|\\s)[A-Z]?[+-]?(?:nan|inf(?:inity)?)(?=\\s|$)",
                                                QRegularExpression::CaseInsensitiveOption);
        for (const auto& line : QString::fromUtf8(gcode.readAll()).split('\n')) {
            const auto motion = line.section(';', 0, 0);
            finite_motion &= !invalid_number.match(motion).hasMatch();
            const auto feed_match = feed.match(motion);
            if (feed_match.hasMatch()) {
                feedrate = feed_match.captured(1).toDouble();
                positive_feeds &= feedrate > 0;
            }
            if (!line.startsWith("G1 ") || !line.contains("PERIMETER")) continue;
            const auto match = extrusion.match(motion);
            if ((motion.contains(" X") || motion.contains(" Y")) && match.hasMatch() &&
                match.captured(1).toDouble() > 0 && feedrate > 0)
                ++deposition_moves;
        }
    }
    passed &=
        ORNL::Testing::expect(finite_motion && positive_feeds,
                              "Generated motion must contain finite coordinates/extrusion and positive feedrates");
    passed &=
        ORNL::Testing::expect(deposition_moves >= layers.size() && !layers.isEmpty(),
                              "The reloaded cavity must emit positive-extrusion XY perimeter motion; actual moves=" +
                                  std::to_string(deposition_moves));
    return passed;
}
}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    Q_INIT_RESOURCE(configs);
    if (!ORNL::Testing::expect(argc >= 2, "Pass the Boolean mold fixture directory")) return EXIT_FAILURE;
    QTemporaryDir temporary;
    const QDir fixtures(argv[1]);
    const QDir output(argc > 2 ? QString(argv[2]) : temporary.path());
    if (!ORNL::Testing::expect(temporary.isValid() && QDir().mkpath(output.path()),
                               "Could not create Boolean fixture test storage"))
        return EXIT_FAILURE;
    auto settings = ORNL::GSM->getGlobal();
    settings->setSetting(ORNL::PRS::MachineSetup::kSyntax, static_cast<int>(ORNL::GcodeSyntax::kMarlin));
    settings->setSetting(ORNL::PRS::Dimensions::kBuildVolumeType,
                         static_cast<int>(ORNL::BuildVolumeType::kRectangular));
    for (const auto& key : {ORNL::PRS::Dimensions::kXMin, ORNL::PRS::Dimensions::kYMin})
        settings->setSetting(key, -100000.0);
    for (const auto& key : {ORNL::PRS::Dimensions::kXMax, ORNL::PRS::Dimensions::kYMax, ORNL::PRS::Dimensions::kZMax})
        settings->setSetting(key, 100000.0);
    settings->setSetting(ORNL::PRS::Dimensions::kZMin, 0.0);
    settings->setSetting(ORNL::PRS::Dimensions::kEnableW, false);
    settings->setSetting(ORNL::PRS::MachineSpeed::kZSpeed, 5000.0);
    settings->setSetting(ORNL::PS::Slicing::kSlicingMode, static_cast<int>(ORNL::SlicingMode::kPlanar));
    settings->setSetting(ORNL::PS::Layer::kLayerHeight, 2000.0);
    settings->setSetting(ORNL::PS::Layer::kNozzleDiameter, 3000.0);
    settings->setSetting(ORNL::PS::Layer::kBeadWidth, 3000.0);
    settings->setSetting(ORNL::PS::Layer::kSpeed, 100000.0);
    settings->setSetting(ORNL::PS::Layer::kEnableVariableLayerHeight, false);
    settings->setSetting(ORNL::PS::Slicing::kSlicePlaneNormalX, 0.0);
    settings->setSetting(ORNL::PS::Slicing::kSlicePlaneNormalY, 0.0);
    settings->setSetting(ORNL::PS::Slicing::kSlicePlaneNormalZ, 1.0);
    settings->setSetting(ORNL::PS::SpecialModes::kEnableFixModel, false);
    settings->setSetting(ORNL::PS::SpecialModes::kEnableOversize, false);
    settings->setSetting(ORNL::MS::Filament::kRelative, true);
    settings->setSetting(ORNL::MS::Filament::kFilamentBAxis, false);
    settings->setSetting(ORNL::MS::Filament::kDiameter, 1750.0);
    settings->setSetting(ORNL::PS::Perimeter::kEnable, true);
    settings->setSetting(ORNL::PS::Perimeter::kCount, 1);
    settings->setSetting(ORNL::PS::Perimeter::kBeadWidth, 3000.0);
    settings->setSetting(ORNL::PS::Perimeter::kExtrusionMultiplier, 1.0);
    settings->setSetting(ORNL::PS::Perimeter::kSpeed, 100000.0);
    settings->setSetting(ORNL::PS::Travel::kSpeed, 100000.0);
    settings->setSetting(ORNL::PS::Inset::kEnable, false);
    settings->setSetting(ORNL::PS::Infill::kEnable, false);
    settings->setSetting(ORNL::PS::Support::kEnable, false);
    settings->setSetting(ORNL::PS::Skin::kEnable, false);
    settings->setSetting(ORNL::PS::LaserScanner::kLaserScanner, false);
    settings->setSetting(ORNL::PS::ThermalScanner::kThermalScanner, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kRaftEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kBrimEnable, false);
    settings->setSetting(ORNL::MS::PlatformAdhesion::kSkirtEnable, false);
    ORNL::PreferencesManager::getInstance()->setImportUnit(ORNL::Distance(ORNL::mm));
    ORNL::PreferencesManager::getInstance()->setUseImplicitTransforms(true);

    QUndoStack undo;
    const auto model = QSharedPointer<ORNL::PartMetaModel>::create();
    model->setUndoStack(&undo);
    QMatrix4x4 placement;
    placement.translate(-30000, 45000, 7000);
    placement.rotate(90, 0, 0, 1);
    const auto load = [&](const QString& name, ORNL::MeshType type) {
        ORNL::CSM->loadModel(fixtures.filePath(name), false, type, true);
        const auto part = ORNL::CSM->getPart(name);
        if (part.isNull()) return QSharedPointer<ORNL::PartMetaItem>();
        const auto item = model->newItem(part);
        auto transform  = placement * part->rootMesh()->transformation();
        for (int axis = 0; axis < 3; ++axis) transform(axis, 3) *= ORNL::Constants::OpenGL::kObjectToView;
        item->setTransformation(transform);
        return item;
    };
    const auto blank = load("blank.stl", ORNL::MeshType::kBuild);
    const auto mold  = load("mold.stl", ORNL::MeshType::kReference);
    if (!ORNL::Testing::expect(!blank.isNull() && !mold.isNull() && blank->part()->rootMesh()->isClosed() &&
                                   mold->part()->rootMesh()->isClosed() &&
                                   blank->part()->rootMesh()->faces().size() == 12 &&
                                   mold->part()->rootMesh()->faces().size() == 384,
                               "The normal importer must load both committed STL inputs as complete closed models"))
        return EXIT_FAILURE;
    auto imported_expected =
        ORNL::MeshLoader::LoadMeshes(fixtures.filePath("expected_cavity.stl"), ORNL::MeshType::kReference);
    if (!ORNL::Testing::expect(imported_expected.size() == 1 && imported_expected.first().mesh->faces().size() == 192,
                               "The independently constructed expected cavity must import completely"))
        return EXIT_FAILURE;
    auto expected = imported_expected.first().mesh.dynamicCast<ORNL::ClosedMesh>();
    std::free(imported_expected.first().raw_data);
    if (!expected) return EXIT_FAILURE;
    expected->setTransformation(placement * expected->transformation());
    bool passed = expectedSolid(expected, "Direct expected cavity fixture");
    QString error;
    const auto result = model->booleanItems({mold, blank}, blank, ORNL::MeshBoolean::Operation::kDifference, &error);
    if (!ORNL::Testing::expect(!result.isNull() && error.isEmpty(),
                               "Imported mold subtraction failed: " + error.toStdString()))
        return EXIT_FAILURE;
    passed &= expectedSolid(result->part()->rootMesh().dynamicCast<ORNL::ClosedMesh>(), "Imported mold Boolean result");
    passed &= ORNL::Testing::expect(blank->meshType() == ORNL::MeshType::kReference &&
                                        mold->meshType() == ORNL::MeshType::kReference &&
                                        result->meshType() == ORNL::MeshType::kBuild,
                                    "Only the computed cavity must remain printable");
    mold->setVisible(false);
    blank->setVisible(false);
    // Saving in the GUI synchronizes live view poses through PartWidget::updatePartTransformations.
    for (const auto& item : model->items()) {
        auto transform = item->transformation();
        for (int axis = 0; axis < 3; ++axis) transform(axis, 3) *= ORNL::Constants::OpenGL::kViewToObject;
        item->part()->setTransformation(transform);
    }
    const QString result_name  = result->part()->name();
    const QString project_path = output.filePath("curved-mold.s2p");
    ORNL::SessionLoader saver(project_path, true);
    saver.run();
    passed &= ORNL::Testing::expect(QFileInfo(project_path).isFile() && QFileInfo(project_path).size() > 0,
                                    "The curved mold scene must save as an actual project archive");
    model->clearItems();
    ORNL::CSM->clearParts();
    for (const auto& data : ORNL::CSM->models()) std::free(data.model);
    ORNL::CSM->models().clear();
    ORNL::SessionLoader loader(project_path, false);
    loader.run();
    const auto loaded       = ORNL::CSM->getPart(result_name);
    const auto loaded_mold  = ORNL::CSM->getPart("mold.stl");
    const auto loaded_blank = ORNL::CSM->getPart("blank.stl");
    if (!ORNL::Testing::expect(ORNL::CSM->parts().size() == 3 && loaded && loaded_mold && loaded_blank &&
                                   ORNL::CSM->models().contains("mold.stl") &&
                                   ORNL::CSM->models().contains("blank.stl"),
                               "A fresh project reload must reconstruct the embedded STL sources and generated cavity"))
        return EXIT_FAILURE;
    passed &= expectedSolid(loaded->rootMesh().dynamicCast<ORNL::ClosedMesh>(), "Reloaded generated cavity");
    passed &= ORNL::Testing::expect(!loaded_mold->isVisible() && !loaded_blank->isVisible() &&
                                        loaded_mold->getMeshType() == ORNL::MeshType::kReference &&
                                        loaded_blank->getMeshType() == ORNL::MeshType::kReference &&
                                        loaded->getMeshType() == ORNL::MeshType::kBuild,
                                    "Project reload must retain hidden reference inputs and one printable cavity");
    passed &= sliceAndCheck(output.filePath("curved-mold.gcode"), loaded);
    auto range_settings = QSharedPointer<ORNL::SettingsBase>::create();
    range_settings->setSetting(ORNL::PS::Layer::kLayerHeight, 1000.0);
    loaded->createSettingsRange(0, 0, range_settings);
    ORNL::GCodeLoader visualization(output.filePath("curved-mold.gcode"), false);
    bool checked_height = false;
    QObject::connect(&visualization, &ORNL::GCodeLoader::gcodeLoadedVisualization,
                     [&](const QVector<QVector<QSharedPointer<ORNL::SegmentBase>>>& layers) {
                         if (layers.size() < 2) return;
                         for (const auto& segment : layers[1]) {
                             if (segment->displayHeight() <= 0) continue;
                             checked_height = true;
                             passed &= ORNL::Testing::expect(
                                 ORNL::Testing::near(segment->displayHeight(),
                                                     1000.0 * ORNL::Constants::OpenGL::kObjectToView, 1e-5),
                                 "Reference operands must not suppress the result's layer-range display height");
                         }
                     });
    visualization.run();
    passed &= ORNL::Testing::expect(checked_height, "The loader must emit layer-range visualization segments");
    passed &= ORNL::Testing::expect(loaded_mold->steps().isEmpty() && loaded_blank->steps().isEmpty(),
                                    "Neither imported reference source may acquire toolpaths");
    ORNL::CSM->clearParts();
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
