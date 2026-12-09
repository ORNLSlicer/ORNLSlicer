#pragma once

#include <QSharedPointer>
#include <QString>
#include <QVector>
#include <atomic>

#include "geometry/mesh/closed_mesh.h"

namespace ORNL {
//! \brief Computes solid Boolean results without modifying the source meshes.
class MeshBoolean {
   public:
    enum class Operation { kUnion, kDifference };
    enum class Stage { kValidating, kComputing, kCheckingResult, kFinished };

    struct Control {
        std::atomic_bool cancelled {false};
        std::atomic_int progress {0};
        std::atomic<Stage> stage {Stage::kValidating};
    };

    //! \brief Cheap snapshots of aligned source arrays and their world placement for worker-side preparation.
    struct Operand {
        QVector<MeshVertex> vertices;
        QVector<MeshFace> faces;
        QMatrix4x4 transform;
    };

    static QSharedPointer<ClosedMesh> compute(const QVector<Operand>& operands, Operation operation,
                                              QString* error = nullptr, Control* control = nullptr);

    //! \brief Combines meshes in their current coordinates; difference subtracts all later meshes from the first.
    //! \return A new closed mesh, or null with an error when the inputs or result are not valid solids.
    //! Cancellation returns null with an empty error. Control must remain alive until this call returns.
    static QSharedPointer<ClosedMesh> compute(const QVector<QSharedPointer<ClosedMesh>>& meshes, Operation operation,
                                              QString* error = nullptr, Control* control = nullptr);
};
}  // namespace ORNL
