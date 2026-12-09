#pragma once

#include <QDialog>
#include <QFutureWatcher>
#include <QTimer>

#include "geometry/mesh/mesh_boolean.h"

class QLabel;
class QProgressBar;
class QPushButton;

namespace ORNL {
//! \brief Owns a cancellable mesh calculation; scene changes remain on the caller's UI thread.
class BooleanOperationDialog : public QDialog {
    Q_OBJECT
   public:
    explicit BooleanOperationDialog(QWidget* parent = nullptr);
    ~BooleanOperationDialog() override;
    QSharedPointer<ClosedMesh> compute(const QVector<MeshBoolean::Operand>& meshes, MeshBoolean::Operation operation,
                                       QString* error);
    void reject() override;

   private:
    struct Result {
        QSharedPointer<ClosedMesh> mesh;
        QString error;
    };
    void refreshProgress();
    MeshBoolean::Control m_control;
    QFutureWatcher<Result> m_watcher;
    QTimer m_timer;
    QLabel* m_status;
    QProgressBar* m_progress;
    QPushButton* m_cancel;
};
}  // namespace ORNL
