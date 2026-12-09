#include "geometry/mesh/mesh_boolean.h"

#include <algorithm>
#include <exception>
#include <utility>
#include <vector>

#include <CGAL/Exact_predicates_exact_constructions_kernel.h>
#include <CGAL/Polygon_mesh_processing/corefinement.h>
#include <CGAL/Polygon_mesh_processing/measure.h>
#include <CGAL/Polygon_mesh_processing/orientation.h>
#include <CGAL/Polygon_mesh_processing/self_intersections.h>
#include <CGAL/Polyhedron_3.h>
#include <CGAL/boost/graph/copy_face_graph.h>
#include <CGAL/boost/graph/helpers.h>
#include <CGAL/number_utils.h>

namespace ORNL {
namespace {
namespace PMP         = CGAL::Polygon_mesh_processing;
using ExactKernel     = CGAL::Exact_predicates_exact_constructions_kernel;
using ExactPolyhedron = CGAL::Polyhedron_3<ExactKernel>;

struct Cancelled {};

void checkCancelled(MeshBoolean::Control* control) {
    if (control && control->cancelled.load(std::memory_order_relaxed)) throw Cancelled {};
}

void reportProgress(MeshBoolean::Control* control, MeshBoolean::Stage stage, int progress) {
    checkCancelled(control);
    if (!control) return;
    control->stage.store(stage, std::memory_order_relaxed);
    control->progress.store(std::max(progress, control->progress.load(std::memory_order_relaxed)),
                            std::memory_order_relaxed);
}

template <class PointMap>
struct CancellablePointMap {
    using key_type   = typename boost::property_traits<PointMap>::key_type;
    using value_type = typename boost::property_traits<PointMap>::value_type;
    using reference  = typename boost::property_traits<PointMap>::reference;
    using category   = typename boost::property_traits<PointMap>::category;

    PointMap points;
    MeshBoolean::Control* control;

    friend reference get(const CancellablePointMap& map, key_type vertex) {
        checkCancelled(map.control);
        return get(map.points, vertex);
    }
    friend void put(const CancellablePointMap& map, key_type vertex, const value_type& point) {
        checkCancelled(map.control);
        put(map.points, vertex, point);
    }
};

template <class Mesh>
auto cancellablePoints(Mesh& mesh, MeshBoolean::Control* control) {
    auto points = get(CGAL::vertex_point, mesh);
    return CancellablePointMap<decltype(points)> {points, control};
}

struct ProgressVisitor : PMP::Corefinement::Default_visitor<ExactPolyhedron> {
    MeshBoolean::Control* control;
    ExactPolyhedron& first;
    ExactPolyhedron& second;
    int begin;
    int end;
    mutable int phase_begin   = 0;
    mutable int phase_end     = 0;
    mutable std::size_t count = 0;
    mutable std::size_t total = 0;
    mutable int edge_pass     = 0;

    ProgressVisitor(MeshBoolean::Control* control, ExactPolyhedron& first, ExactPolyhedron& second, int begin, int end)
        : control(control), first(first), second(second), begin(begin), end(end) {}

    void report(int progress) const {
        reportProgress(control, MeshBoolean::Stage::kComputing, begin + (end - begin) * progress / 100);
    }
    void start(int phase_start, int phase_finish, std::size_t size) const {
        phase_begin = phase_start;
        phase_end   = phase_finish;
        count       = 0;
        total       = size;
        report(phase_begin);
    }
    void step() const {
        ++count;
        report(phase_begin + (phase_end - phase_begin) * std::min(count, total) / std::max<std::size_t>(total, 1));
    }

    void start_filtering_intersections() const {
        report(0);
    }
    void progress_filtering_intersections(double) const {
        checkCancelled(control);
    }
    void end_filtering_intersections() const {
        report(20);
    }
    void start_handling_intersection_of_coplanar_faces(std::size_t size) const {
        start(20, 35, size);
    }
    void intersection_of_coplanar_faces_step() const {
        step();
    }
    void end_handling_intersection_of_coplanar_faces() const {
        report(35);
    }
    void start_handling_edge_face_intersections(std::size_t size) const {
        start(35 + edge_pass * 12, 47 + edge_pass * 13, size);
        ++edge_pass;
    }
    void edge_face_intersections_step() const {
        step();
    }
    void end_handling_edge_face_intersections() const {
        report(phase_end);
    }
    void start_triangulating_faces(std::size_t size) const {
        start(60, 85, size);
    }
    void triangulating_faces_step() const {
        step();
    }
    void end_triangulating_faces() const {
        report(85);
    }
    void start_building_output() const {
        start(85, 100, num_faces(first) + num_faces(second));
    }
    void end_building_output() const {
        report(100);
    }
    void before_face_copy(face_descriptor, const ExactPolyhedron&, ExactPolyhedron&) {
        step();
    }
    void before_edge_copy(halfedge_descriptor, const ExactPolyhedron&, ExactPolyhedron&) {
        checkCancelled(control);
    }
    void before_vertex_copy(vertex_descriptor, const ExactPolyhedron&, ExactPolyhedron&) {
        checkCancelled(control);
    }
    void filter_coplanar_edges() const {
        checkCancelled(control);
    }
    void detect_patches() const {
        checkCancelled(control);
    }
    void classify_patches() const {
        checkCancelled(control);
    }
    void classify_intersection_free_patches(const ExactPolyhedron&) const {
        checkCancelled(control);
    }
};
}  // namespace

QSharedPointer<ClosedMesh> MeshBoolean::compute(const QVector<Operand>& operands, Operation operation, QString* error,
                                                Control* control) {
    if (error) error->clear();
    try {
        QVector<QSharedPointer<ClosedMesh>> meshes;
        for (const auto& operand : operands) {
            checkCancelled(control);
            auto vertices = operand.vertices;
            for (auto& vertex : vertices) {
                checkCancelled(control);
                vertex.transform(operand.transform);
            }
            meshes.append(QSharedPointer<ClosedMesh>::create(vertices, operand.faces));
        }
        return compute(meshes, operation, error, control);
    } catch (const Cancelled&) { return nullptr; } catch (const std::exception& exception) {
        if (error) *error = QString("Boolean operation failed: %1").arg(exception.what());
        return nullptr;
    }
}

QSharedPointer<ClosedMesh> MeshBoolean::compute(const QVector<QSharedPointer<ClosedMesh>>& meshes, Operation operation,
                                                QString* error, Control* control) {
    if (error) error->clear();
    const auto fail = [error](const QString& message) -> QSharedPointer<ClosedMesh> {
        if (error) *error = message;
        return nullptr;
    };
    if (meshes.size() < 2) return fail("Select at least two closed models for a Boolean operation.");

    try {
        reportProgress(control, Stage::kValidating, 0);
        std::vector<ExactPolyhedron> operands;
        operands.reserve(meshes.size());
        for (qsizetype i = 0; i < meshes.size(); ++i) {
            reportProgress(control, Stage::kValidating, 20 * i / meshes.size());
            if (meshes[i].isNull()) return fail("Boolean operations require closed models.");
            auto source = meshes[i]->polyhedron();
            ExactPolyhedron operand;
            CGAL::copy_face_graph(source, operand,
                                  CGAL::parameters::vertex_point_map(cancellablePoints(source, control)));
            const auto parameters = CGAL::parameters::vertex_point_map(cancellablePoints(operand, control));
            if (operand.empty() || !CGAL::is_triangle_mesh(operand) || !CGAL::is_closed(operand) ||
                PMP::does_self_intersect(operand, parameters))
                return fail(QString("Model %1 must be a closed triangle mesh without self-intersections.").arg(i + 1));

            PMP::orient_to_bound_a_volume(operand, parameters);
            if (!PMP::does_bound_a_volume(operand, parameters) || PMP::volume(operand, parameters) <= 0)
                return fail(QString("Model %1 does not enclose a valid solid volume.").arg(i + 1));
            operands.push_back(std::move(operand));
            reportProgress(control, Stage::kValidating, 20 * (i + 1) / meshes.size());
        }

        ExactPolyhedron result = std::move(operands.front());
        for (std::size_t i = 1; i < operands.size(); ++i) {
            const int begin = 20 + 65 * (i - 1) / (operands.size() - 1);
            const int end   = 20 + 65 * i / (operands.size() - 1);
            reportProgress(control, Stage::kComputing, begin);
            ExactPolyhedron output;
            ProgressVisitor visitor(control, result, operands[i], begin, end);
            const auto first_parameters =
                CGAL::parameters::vertex_point_map(cancellablePoints(result, control)).visitor(visitor);
            const auto second_parameters = CGAL::parameters::vertex_point_map(cancellablePoints(operands[i], control));
            const bool valid =
                operation == Operation::kUnion
                    ? PMP::corefine_and_compute_union(result, operands[i], output, first_parameters, second_parameters)
                    : PMP::corefine_and_compute_difference(result, operands[i], output, first_parameters,
                                                           second_parameters);
            if (!valid)
                return fail("The Boolean result is not a manifold solid. Adjust the model placement and retry.");
            if (output.empty()) return fail("The Boolean operation leaves no solid geometry.");
            result = std::move(output);
            reportProgress(control, Stage::kComputing, end);
        }

        reportProgress(control, Stage::kCheckingResult, 85);
        // ClosedMesh stores source vertices as floats and rebuilds from them on later transforms.
        for (auto& point : result.points()) {
            checkCancelled(control);
            point = ExactKernel::Point_3(static_cast<float>(CGAL::to_double(point.x())),
                                         static_cast<float>(CGAL::to_double(point.y())),
                                         static_cast<float>(CGAL::to_double(point.z())));
        }
        reportProgress(control, Stage::kCheckingResult, 88);
        for (auto face : CGAL::faces(result)) {
            checkCancelled(control);
            const auto edge = face->halfedge();
            if (CGAL::collinear(edge->vertex()->point(), edge->next()->vertex()->point(),
                                edge->next()->next()->vertex()->point()))
                return fail("The Boolean result has features too small for model coordinate precision.");
        }
        reportProgress(control, Stage::kCheckingResult, 90);
        const auto parameters = CGAL::parameters::vertex_point_map(cancellablePoints(result, control));
        if (PMP::does_self_intersect(result, parameters) || !PMP::does_bound_a_volume(result, parameters) ||
            PMP::volume(result, parameters) <= 0)
            return fail("The Boolean result is not a valid solid at model coordinate precision.");

        MeshTypes::Polyhedron output;
        reportProgress(control, Stage::kCheckingResult, 95);
        CGAL::copy_face_graph(result, output, parameters);
        reportProgress(control, Stage::kCheckingResult, 98);
        auto mesh = QSharedPointer<ClosedMesh>::create(std::move(output));
        reportProgress(control, Stage::kFinished, 100);
        return mesh;
    } catch (const Cancelled&) { return nullptr; } catch (const std::exception& exception) {
        return fail(QString("Boolean operation failed: %1").arg(exception.what()));
    }
}
}  // namespace ORNL
