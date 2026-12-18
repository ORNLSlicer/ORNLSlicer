#include <QCoreApplication>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <thread>

#include "geometry/mesh/mesh_boolean.h"
#include "geometry/mesh/mesh_factory.h"
#include "test_utils.h"

namespace {
using ORNL::MeshBoolean;

QSharedPointer<ORNL::ClosedMesh> box(float x, float y, float z, QVector3D translation = {}) {
    auto mesh = QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateBoxMesh(x, y, z));
    QMatrix4x4 transform;
    transform.translate(translation);
    mesh->setTransformation(transform);
    return mesh;
}

bool checkVolume(QSharedPointer<ORNL::ClosedMesh> mesh, double expected, const char* message) {
    return ORNL::Testing::expect(!mesh.isNull() && ORNL::Testing::near(mesh->volume()(), expected, 0.01), message);
}

bool unchanged(QSharedPointer<ORNL::ClosedMesh> mesh, const QVector<ORNL::MeshVertex>& vertices, qsizetype faces,
               const QMatrix4x4& transform) {
    const auto current = mesh->vertices();
    if (current.size() != vertices.size() || mesh->faces().size() != faces || mesh->transformation() != transform)
        return false;
    for (qsizetype i = 0; i < current.size(); ++i) {
        if (current[i].location != vertices[i].location) return false;
    }
    return true;
}

bool progressAndCancellation() {
    auto first  = box(10, 10, 10);
    auto second = box(10, 10, 10, {5, 0, 0});
    MeshBoolean::Control completed;
    QString error;
    auto result = MeshBoolean::compute({first, second}, MeshBoolean::Operation::kUnion, &error, &completed);
    bool passed = ORNL::Testing::expect(!result.isNull() && error.isEmpty() && completed.progress.load() == 100 &&
                                            completed.stage.load() == MeshBoolean::Stage::kFinished,
                                        "Successful operations must publish completed progress.");
    MeshBoolean::Control cancelled;
    cancelled.cancelled.store(true);
    error  = "Previous error";
    result = MeshBoolean::compute({first, second}, MeshBoolean::Operation::kUnion, &error, &cancelled);
    passed &= ORNL::Testing::expect(result.isNull() && error.isEmpty() && cancelled.progress.load() < 100,
                                    "A cancelled operation must return no mesh or failure message.");

    // Enough intersecting faces to observe a visitor step inside one Boolean operation.
    auto detailed_first =
        QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateCylinderMesh(10000, 20000, 512));
    auto detailed_second =
        QSharedPointer<ORNL::ClosedMesh>::create(ORNL::MeshFactory::CreateCylinderMesh(10000, 20000, 512));
    QMatrix4x4 transform;
    transform.translate(4000, 0, 2000);
    transform.rotate(17, 0, 1, 0);
    detailed_second->setTransformation(transform);
    const auto original_vertices = detailed_second->vertices();
    const auto original_faces    = detailed_second->faces().size();
    MeshBoolean::Control during_compute;
    std::atomic_bool finished {false};
    std::thread worker([&] {
        result = MeshBoolean::compute({detailed_first, detailed_second}, MeshBoolean::Operation::kUnion, &error,
                                      &during_compute);
        finished.store(true);
    });
    bool cancelled_inside = false;
    bool monotonic        = true;
    int previous_progress = 0;
    const auto deadline   = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!finished.load() && std::chrono::steady_clock::now() < deadline) {
        const int progress = during_compute.progress.load();
        monotonic &= progress >= previous_progress;
        previous_progress = progress;
        if (progress >= 44 && progress < 85 && during_compute.stage.load() == MeshBoolean::Stage::kComputing) {
            cancelled_inside = true;
            during_compute.cancelled.store(true);
            break;
        }
        std::this_thread::yield();
    }
    during_compute.cancelled.store(true);
    worker.join();
    passed &= ORNL::Testing::expect(
        cancelled_inside && result.isNull() && error.isEmpty() && during_compute.progress.load() < 100 && monotonic,
        "Cancellation during a corefinement visitor step must stop one operation cleanly; " + error.toStdString());
    passed &= ORNL::Testing::expect(unchanged(detailed_second, original_vertices, original_faces, transform),
                                    "Cancelling corefinement must retain source vertices, faces, and transforms.");
    return passed;
}
}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    bool passed = true;
    QString error;
    auto subject                 = box(10, 10, 10, QVector3D(20, 30, 40));
    auto cutter                  = box(6, 12, 12, QVector3D(25, 29, 39));
    const auto subject_vertices  = subject->vertices();
    const auto cutter_vertices   = cutter->vertices();
    const auto subject_transform = subject->transformation();
    const auto cutter_transform  = cutter->transformation();
    const auto subject_faces     = subject->faces().size();
    const auto cutter_faces      = cutter->faces().size();

    auto result = MeshBoolean::compute({subject, cutter}, MeshBoolean::Operation::kDifference, &error);
    passed &= checkVolume(result, 500, "Subtracting a translated cutter must use current world coordinates.");
    passed &= ORNL::Testing::expect(error.isEmpty(), "Successful Boolean operations must clear the error.");
    if (!result.isNull()) {
        passed &= ORNL::Testing::expect(ORNL::Testing::near3DPoint(result->min(), 20, 30, 40) &&
                                            ORNL::Testing::near3DPoint(result->max(), 25, 40, 50),
                                        "Subtraction must preserve the world placement of the remaining solid.");
        result->setTransformation(QMatrix4x4());
        passed &= checkVolume(result, 500, "Transforming a Boolean result must retain the computed geometry.");
    }
    result = MeshBoolean::compute({subject, cutter}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 1364, "Union must add overlapping volumes without double-counting their overlap.");

    auto third = box(2, 12, 12, QVector3D(19, 29, 39));
    result     = MeshBoolean::compute({subject, cutter, third}, MeshBoolean::Operation::kDifference, &error);
    passed &= checkVolume(result, 400, "Difference must subtract every selected cutter.");
    result = MeshBoolean::compute({subject, cutter, third}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 1552, "Union must combine more than two selected models.");

    auto disjoint = box(2, 3, 4, QVector3D(100, 100, 100));
    result        = MeshBoolean::compute({subject, disjoint}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 1024, "A disjoint union must retain every solid component.");
    result = MeshBoolean::compute({subject, disjoint}, MeshBoolean::Operation::kDifference, &error);
    passed &= checkVolume(result, 1000, "A disjoint cutter must leave the subject intact.");

    auto adjacent = box(10, 10, 10, QVector3D(30, 30, 40));
    result        = MeshBoolean::compute({subject, adjacent}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 2000, "Face-touching models must unite into one solid.");
    result = MeshBoolean::compute({subject, adjacent}, MeshBoolean::Operation::kDifference, &error);
    passed &= checkVolume(result, 1000, "A cutter touching only a boundary must not remove solid material.");
    result = MeshBoolean::compute({subject, subject}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 1000, "Coincident models must produce one copy of their union.");
    passed &= ORNL::Testing::expect(
        MeshBoolean::compute({subject, subject}, MeshBoolean::Operation::kDifference, &error).isNull() &&
            !error.isEmpty(),
        "Subtracting a coincident model must report an empty result.");

    auto mirrored = box(10, 10, 10);
    QMatrix4x4 reflection;
    reflection.translate(30, 30, 40);
    reflection.scale(-1, 1, 1);
    mirrored->setTransformation(reflection);
    result = MeshBoolean::compute({subject, mirrored}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 1000, "Mirrored operands must have their solid orientation corrected on copies.");

    auto scaled = box(10, 10, 10);
    QMatrix4x4 transformed;
    transformed.translate(200, 300, 400);
    transformed.rotate(35, 0, 0, 1);
    transformed.scale(2, 3, 0.5);
    scaled->setTransformation(transformed);
    result = MeshBoolean::compute({scaled, disjoint}, MeshBoolean::Operation::kUnion, &error);
    passed &= checkVolume(result, 3024, "Boolean operands must retain current rotations and nonuniform scales.");

    passed &= ORNL::Testing::expect(unchanged(subject, subject_vertices, subject_faces, subject_transform) &&
                                        unchanged(cutter, cutter_vertices, cutter_faces, cutter_transform),
                                    "Boolean computation must not mutate source geometry or transformations.");

    auto container = box(20, 20, 20, QVector3D(15, 25, 35));
    auto mold      = MeshBoolean::compute({container, subject}, MeshBoolean::Operation::kDifference, &error);
    passed &= checkVolume(mold, 7000, "A contained cutter must create an enclosed cavity with correct volume.");
    if (!mold.isNull()) {
        mold->setTransformation(QMatrix4x4());
        auto blank = box(12, 12, 12, QVector3D(19, 29, 39));
        result     = MeshBoolean::compute({blank, mold}, MeshBoolean::Operation::kDifference, &error);
        passed &= checkVolume(result, 1000, "Subtracting a hollow mold must recover its enclosed cavity as a solid.");
        if (!result.isNull())
            passed &= ORNL::Testing::expect(ORNL::Testing::near3DPoint(result->min(), 20, 30, 40) &&
                                                ORNL::Testing::near3DPoint(result->max(), 30, 40, 50),
                                            "The recovered mold cavity must retain its world placement.");
    }
    passed &= ORNL::Testing::expect(
        MeshBoolean::compute({subject, container}, MeshBoolean::Operation::kDifference, &error).isNull() &&
            !error.isEmpty(),
        "A fully removed subject must return a useful error without constructing an empty mesh.");
    passed &= ORNL::Testing::expect(
        MeshBoolean::compute({subject}, MeshBoolean::Operation::kUnion, &error).isNull() && !error.isEmpty(),
        "A Boolean operation must require at least two operands.");
    passed &= ORNL::Testing::expect(
        MeshBoolean::compute({subject, nullptr}, MeshBoolean::Operation::kUnion, &error).isNull() && !error.isEmpty(),
        "Missing operands must fail without changing the subject.");

    auto vertices = subject->vertices();
    auto faces    = subject->faces();
    faces.removeLast();
    auto open = QSharedPointer<ORNL::ClosedMesh>::create(vertices, faces);
    passed &= ORNL::Testing::expect(
        MeshBoolean::compute({subject, open}, MeshBoolean::Operation::kDifference, &error).isNull() && !error.isEmpty(),
        "A mesh carrying a closed flag but an open surface must be rejected.");

    vertices                = subject->vertices();
    faces                   = subject->faces();
    const int vertex_offset = vertices.size();
    vertices.append(cutter->vertices());
    for (auto face : cutter->faces()) {
        for (int& index : face.vertex_index) index += vertex_offset;
        faces.append(face);
    }
    auto self_intersecting = QSharedPointer<ORNL::ClosedMesh>::create(vertices, faces);
    passed &= ORNL::Testing::expect(
        MeshBoolean::compute({subject, self_intersecting}, MeshBoolean::Operation::kUnion, &error).isNull() &&
            !error.isEmpty(),
        "Intersecting shells in one operand must be rejected before corefinement.");
    passed &= ORNL::Testing::expect(unchanged(subject, subject_vertices, subject_faces, subject_transform),
                                    "Failed Boolean operations must leave the original subject intact.");
    passed &= progressAndCancellation();
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
