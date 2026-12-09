#include "windows/dialogs/boolean_operation_dialog.h"

#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

#include <QtConcurrent/QtConcurrentRun>

namespace ORNL {
BooleanOperationDialog::BooleanOperationDialog(QWidget* parent) : QDialog(parent) {
    setObjectName("booleanProgressDialog");
    setWindowModality(Qt::ApplicationModal);
    setMinimumWidth(380);
    auto* layout = new QVBoxLayout(this);
    m_status     = new QLabel("Validating models…", this);
    m_progress   = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_cancel = new QPushButton("Cancel", this);
    m_cancel->setObjectName("cancelBoolean");
    layout->addWidget(m_status);
    layout->addWidget(m_progress);
    layout->addWidget(m_cancel, 0, Qt::AlignRight);
    connect(m_cancel, &QPushButton::clicked, this, &BooleanOperationDialog::reject);
    connect(&m_timer, &QTimer::timeout, this, &BooleanOperationDialog::refreshProgress);
    connect(&m_watcher, &QFutureWatcher<Result>::finished, this, [this] {
        m_timer.stop();
        refreshProgress();
        QDialog::done(m_control.cancelled.load() ? QDialog::Rejected : QDialog::Accepted);
    });
}

BooleanOperationDialog::~BooleanOperationDialog() {
    m_control.cancelled.store(true);
    m_watcher.waitForFinished();
}

QSharedPointer<ClosedMesh> BooleanOperationDialog::compute(const QVector<MeshBoolean::Operand>& meshes,
                                                           MeshBoolean::Operation operation, QString* error) {
    setWindowTitle(operation == MeshBoolean::Operation::kUnion ? "Union Models" : "Subtract Models");
    m_timer.start(40);
    m_watcher.setFuture(QtConcurrent::run([this, meshes, operation] {
        Result result;
        result.mesh = MeshBoolean::compute(meshes, operation, &result.error, &m_control);
        return result;
    }));
    if (exec() != QDialog::Accepted) m_control.cancelled.store(true);
    // Application shutdown can exit the modal loop before the worker's finished signal is delivered.
    if (!m_watcher.isFinished()) {
        m_control.cancelled.store(true);
        m_watcher.waitForFinished();
    }
    const auto result = m_watcher.result();
    if (error) *error = m_control.cancelled.load() ? QString() : result.error;
    return m_control.cancelled.load() ? nullptr : result.mesh;
}

void BooleanOperationDialog::reject() {
    m_control.cancelled.store(true);
    m_cancel->setEnabled(false);
    m_status->setText("Cancelling…");
}

void BooleanOperationDialog::refreshProgress() {
    m_progress->setValue(m_control.progress.load());
    if (m_control.cancelled.load()) return;
    switch (m_control.stage.load()) {
        case MeshBoolean::Stage::kValidating:
            m_status->setText("Validating models…");
            break;
        case MeshBoolean::Stage::kComputing:
            m_status->setText("Computing solid geometry…");
            break;
        case MeshBoolean::Stage::kCheckingResult:
            m_status->setText("Checking result…");
            break;
        case MeshBoolean::Stage::kFinished:
            m_status->setText("Complete");
            break;
    }
}
}  // namespace ORNL
