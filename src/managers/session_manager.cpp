
#include "managers/session_manager.h"

#include <QCoreApplication>
#include <QStandardPaths>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include <qcontainerfwd.h>
#include <qdir.h>
#include <qfiledevice.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qlogging.h>
#include <qmatrix4x4.h>
#include <qobject.h>
#include <qsharedpointer.h>
#include <qtmetamacros.h>
#include <qtypes.h>

#include "configs/settings_base.h"
#include "gcode/gcode_meta.h"
#include "geometry/mesh/closed_mesh.h"
#include "geometry/mesh/mesh_base.h"
#include "geometry/mesh/mesh_factory.h"
#include "geometry/mesh/open_mesh.h"
#include "managers/preferences_manager.h"
#include "managers/settings/settings_manager.h"
#include "part/part.h"
#include "threading/mesh_loader.h"
#include "threading/session_loader.h"
#include "threading/slicers/cylindrical_slicer.h"
#include "threading/slicers/image_slicer.h"
#include "threading/slicers/planar_slicer.h"
#include "units/derivative_units.h"
#include "units/unit.h"
#include "utilities/constants.h"
#include "utilities/enums.h"
#include "utilities/qt_json_conversion.h"
#include "utilities/runtime_diagnostics.h"
#include "widgets/part_widget/model/part_meta_item.h"

namespace ORNL {
namespace {
constexpr int kMaxRecentFiles = 10;

bool supportsCylindricalSlicing(GcodeSyntax syntax) {
    return syntax == GcodeSyntax::kArcSpecialties;
}

QString absoluteFilePath(const QString& path) {
    return QFileInfo(path).absoluteFilePath();
}

bool hasSuffix(const QString& path, const QStringList& suffixes) {
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

QStringList readStringList(const fifojson& j, const char* key) {
    QStringList values;
    if (!j.contains(key) || !j[key].is_array()) return values;

    for (const fifojson& value : j[key]) {
        if (!value.is_string()) continue;

        values.push_back(QString::fromStdString(value.get<std::string>()));
    }

    return values;
}

QStringList sanitizedRecentFiles(const QStringList& files, const QStringList& suffixes) {
    QStringList result;
    for (const QString& file : files) {
        const QString path = absoluteFilePath(file);
        if (path.isEmpty() || !hasSuffix(path, suffixes) || result.contains(path)) continue;

        result.push_back(path);
        if (result.size() >= kMaxRecentFiles) break;
    }

    return result;
}

void addRecentFile(QStringList& files, QString path) {
    path = absoluteFilePath(path);
    if (path.isEmpty()) return;

    files.removeAll(path);
    files.prepend(path);

    while (files.size() > kMaxRecentFiles) { files.removeLast(); }
}

fifojson stringListToJson(const QStringList& values) {
    fifojson result = fifojson::array();
    for (const QString& value : values) { result.push_back(value); }
    return result;
}
}  // namespace

QSharedPointer<SessionManager> SessionManager::m_singleton = QSharedPointer<SessionManager>();

QSharedPointer<SessionManager> SessionManager::getInstance() {
    if (m_singleton.isNull()) { m_singleton.reset(new SessionManager()); }
    return m_singleton;
}

SessionManager::SessionManager() : m_file(QString()), m_dirty_history(false), m_sensor_files_generated(false) {
    // Create static location for gcode output for session
    QString appPathStr = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir appPath(appPathStr);
    QString httpAppLocationStr = QDir::temp().absolutePath() + "/http_config";
    QDir httpConfigPath(httpAppLocationStr);
    try {
        if (!appPath.exists()) QDir().mkpath(appPathStr);

        if (!httpConfigPath.exists()) QDir().mkpath(httpAppLocationStr);
    } catch (...) { qWarning() << "Check your path, cannot create directory:" + appPathStr; }

    defaultGcodeFile = appPath.filePath("gcode_output");
    loadHistory();

    // clear any temp STLs created from http import
    appPath.setNameFilters(QStringList() << "*.stl");
    appPath.setFilter(QDir::Files);
    for (QString tempStls : appPath.entryList()) { appPath.remove(tempStls); }
}

SessionManager::~SessionManager() {
    // Free the C allocated memory.
    for (model_data file : m_models) { free(file.model); }
    saveHistory();
}

void SessionManager::loadHistory() {
    QDir path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QFile file(path.filePath("app.history"));

    if (file.exists()) {
        file.open(QIODevice::ReadOnly);
        QString history         = file.readAll();
        fifojson j              = json::parse(history.toStdString());
        QString defaultLocation = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);

        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kPrinter,
                                             QString::fromStdString(j.value("printer_setting", "LFAM_03in")));
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kMaterial,
                                             QString::fromStdString(j.value("material_setting", "LFAM_03in")));
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kProfile,
                                             QString::fromStdString(j.value("profile_setting", "LFAM_03in")));
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kExperimental,
                                             QString::fromStdString(j.value("experimental_setting", "LFAM_03in")));

        m_most_recent_model_location                    = j.value("model_location", defaultLocation);
        m_most_recent_project_location                  = j.value("project_location", defaultLocation);
        m_most_recent_gcode_location                    = j.value("gcode_location", defaultLocation);
        m_most_recent_setting_folder_location           = j.value("setting_folder_location", defaultLocation);
        m_most_recent_layer_bar_setting_folder_location = j.value("layer_bar_setting_folder_location", defaultLocation);
        m_most_recent_http_config                       = j.value("http_config", QString());
        m_recent_project_files = sanitizedRecentFiles(readStringList(j, "recent_project_files"), {"s2p"});
        m_recent_model_files =
            sanitizedRecentFiles(readStringList(j, "recent_model_files"), {"stl", "3mf", "obj", "amf", "step", "stp"});

        file.close();
    }
    else {
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kPrinter, "LFAM_03in");
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kMaterial, "LFAM_03in");
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kProfile, "LFAM_03in");
        m_most_recent_setting_history.insert(Constants::Settings::SettingTab::kExperimental, "LFAM_03in");

        m_most_recent_model_location = m_most_recent_project_location = m_most_recent_gcode_location =
            m_most_recent_setting_folder_location = m_most_recent_layer_bar_setting_folder_location =
                QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        m_most_recent_http_config = QString();
        m_recent_project_files.clear();
        m_recent_model_files.clear();

        m_dirty_history = true;
    }
}

void SessionManager::saveHistory() {
    if (m_dirty_history) {
        fifojson j;

        j["printer_setting"]         = m_most_recent_setting_history[Constants::Settings::SettingTab::kPrinter];
        j["material_setting"]        = m_most_recent_setting_history[Constants::Settings::SettingTab::kMaterial];
        j["profile_setting"]         = m_most_recent_setting_history[Constants::Settings::SettingTab::kProfile];
        j["experimental_setting"]    = m_most_recent_setting_history[Constants::Settings::SettingTab::kExperimental];
        j["model_location"]          = m_most_recent_model_location;
        j["project_location"]        = m_most_recent_project_location;
        j["gcode_location"]          = m_most_recent_gcode_location;
        j["setting_folder_location"] = m_most_recent_setting_folder_location;
        j["layer_bar_setting_folder_location"] = m_most_recent_layer_bar_setting_folder_location;
        j["http_config"]                       = m_most_recent_http_config;
        j["recent_project_files"]              = stringListToJson(m_recent_project_files);
        j["recent_model_files"]                = stringListToJson(m_recent_model_files);

        // Causes segfault if QStandardPaths is referenced here?
        // QDir path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir path = m_save_dir;
        QFile file(path.filePath("app.history"));
        file.open(QIODevice::WriteOnly);
        file.write(j.dump(4).c_str());
        file.close();
        m_dirty_history = false;
    }
}

QString SessionManager::sessionFile() {
    return m_file;
}

bool SessionManager::loadModel(QString filename, bool saveLocation, MeshType mt, bool synchRequired, QMatrix4x4 mtrx) {
    QFileInfo file_info(filename);

    if (synchRequired) {
        auto meshes = MeshLoader::LoadMeshes(filename, mt, mtrx, PreferencesManager::getInstance()->getImportUnit());
        for (auto mesh_data : meshes) {
            addPart(mesh_data.mesh, filename, mt);
            if (!m_models.contains(file_info.fileName()))
                m_models.insert(file_info.fileName(), {mesh_data.raw_data, mesh_data.size});
            else
                free(mesh_data.raw_data);
        }
    }
    else {
        MeshLoader* loader = new MeshLoader(filename, mt, mtrx, PreferencesManager::getInstance()->getImportUnit());
        connect(loader, &MeshLoader::finished, loader, &MeshLoader::deleteLater);

        connect(loader, &MeshLoader::error, this, [this](QString msg) { emit forwardStatusUpdate(msg); });

        connect(loader, &MeshLoader::newMesh, this, [this, filename, file_info, mt](MeshLoader::MeshData mesh_data) {
            addPart(mesh_data.mesh, filename, mt);
            if (!m_models.contains(file_info.fileName()))
                m_models.insert(file_info.fileName(), {mesh_data.raw_data, mesh_data.size});
            else
                free(mesh_data.raw_data);
        });
        loader->start();
    }

    if (saveLocation) {
        setMostRecentModelLocation(file_info.absoluteFilePath());
        addRecentModelFile(filename, mt);
    }

    return true;
}

QMap<QString, QSharedPointer<Part>> SessionManager::partsSnapshot() {
    const QMutexLocker lock(&m_load_mutex);
    return m_parts;
}

void SessionManager::addPart(QSharedPointer<Part> new_part, bool notify) {
    m_load_mutex.lock();

    // Try to find a name for this part.
    QString name     = new_part->name();
    QString org_name = name;
    uint count       = 1;

    while (m_parts.contains(name)) {
        name = org_name + "_" + QString::number(count);
        count++;
    }

    new_part->setName(name);
    m_parts.insert(name, new_part);

    if (notify) emit partAdded(new_part);
    m_load_mutex.unlock();
}

void SessionManager::addPart(QSharedPointer<MeshBase> new_mesh, QString filename, MeshType mt) {
    m_load_mutex.lock();
    QSharedPointer<Part> new_part = QSharedPointer<Part>::create(new_mesh, filename, mt);

    // Try to find a name for this part.
    QString file_name;
    if (filename == "")  // filename is blank because the part is being loaded via project import
    {
        file_name        = new_part->name();
        QString org_name = file_name;
        uint count       = 1;

        while (m_parts.contains(file_name)) {
            file_name = org_name + "_" + QString::number(count);
            count++;
        }
    }
    else  // filename exists because the part is being loaded via UI button
    {
        // Find everything after the last /
        QStringList full_name_parts = filename.split("/");
        file_name                   = full_name_parts.at(full_name_parts.size() - 1);
        QString orig_file_name      = file_name;

        // Add a number to duplicated file names
        uint count = 1;
        while (m_parts.contains(file_name)) {
            // Separate at the periods, then join everything before the last period
            QStringList orig_file_name_parts = orig_file_name.split(".");
            QString name;
            for (int i = 0; i < orig_file_name_parts.size() - 1; i++) { name += orig_file_name_parts[i] + "."; }
            name.chop(1);  // Without this, the file name will always include an extra period
            // Add a number to signify a new instance of an existing file name
            file_name = name + "_" + QString::number(count);
            // Re-add the file extension
            file_name += "." + orig_file_name_parts[orig_file_name_parts.size() - 1];
            count++;
        }
    }

    new_part->setName(file_name);
    m_parts.insert(file_name, new_part);

    emit partAdded(new_part);
    m_load_mutex.unlock();
}

void SessionManager::renamePart(QSharedPointer<Part> part, QString new_name) {
    m_parts.remove(part->name());
    part->setName(new_name);
    m_parts.insert(new_name, part);
}

void SessionManager::reloadPart(QSharedPointer<PartMetaItem> pm) {
    QString filename = pm->part()->sourceFilePath();

    if (filename.isNull() || filename.isEmpty() || !(QFileInfo(filename).exists() && QFileInfo(filename).isFile())) {
        emit forwardStatusUpdate("Part reload failed, file \"" + filename + "\", no such source file available");
        return;
    }

    QFileInfo file_info(filename);
    const MeshType mesh_type = pm->part()->getMeshType();
    setMostRecentModelLocation(file_info.absoluteFilePath());
    addRecentModelFile(filename, mesh_type);

    MeshLoader* loader =
        new MeshLoader(filename, mesh_type, QMatrix4x4(), PreferencesManager::getInstance()->getImportUnit());

    connect(loader, &MeshLoader::finished, loader, &MeshLoader::deleteLater);

    connect(loader, &MeshLoader::error, this, [this](QString msg) { emit forwardStatusUpdate(msg); });

    connect(loader, &MeshLoader::newMesh, this, [this, file_info, pm](MeshLoader::MeshData mesh_data) {
        pm->part()->setRootMesh(mesh_data.mesh);

        m_models[file_info.fileName()] = {mesh_data.raw_data, mesh_data.size};

        emit partReloaded(pm);
        emit forwardStatusUpdate("Reloaded part model, file \"" + file_info.fileName() + "\"");
    });
    loader->start();
}

void SessionManager::replacePart(QSharedPointer<PartMetaItem> pm, QString filename) {
    if (filename.isNull() || filename.isEmpty() || !(QFileInfo(filename).exists() && QFileInfo(filename).isFile())) {
        emit forwardStatusUpdate("Part reload failed, file \"" + filename + "\", no such source file available");
        return;
    }

    QFileInfo file_info(filename);
    const MeshType mesh_type = pm->part()->getMeshType();
    setMostRecentModelLocation(file_info.absoluteFilePath());
    addRecentModelFile(filename, mesh_type);

    MeshLoader* loader =
        new MeshLoader(filename, mesh_type, QMatrix4x4(), PreferencesManager::getInstance()->getImportUnit());

    connect(loader, &MeshLoader::finished, loader, &MeshLoader::deleteLater);

    connect(loader, &MeshLoader::error, this, [this](QString msg) { emit forwardStatusUpdate(msg); });

    connect(loader, &MeshLoader::newMesh, this, [this, file_info, pm](MeshLoader::MeshData mesh_data) {
        pm->part()->setSourceFile(file_info.fileName());

        pm->part()->setRootMesh(mesh_data.mesh);

        m_models[file_info.fileName()] = {mesh_data.raw_data, mesh_data.size};

        emit partReloaded(pm);
        emit forwardStatusUpdate("Reloaded part model, file \"" + file_info.fileName() + "\"");
    });
    loader->start();
}

void SessionManager::addCopiedPart(QSharedPointer<Part> new_part) {
    // Try to find a name for this part.
    QString name     = new_part->name();
    QString org_name = name;
    uint count       = 1;

    while (m_parts.contains(name)) {
        name = org_name + "_" + QString::number(count);
        count++;
    }

    new_part->setName(name);

    m_parts.insert(name, new_part);
}

bool SessionManager::removePart(QSharedPointer<Part> part) {
    if (!m_parts.contains(part->name())) return false;

    // Keep the part around for a second so we can emit a removed signal. That way, any object that wants to
    // perform some finals operations on the part can still do so.
    QSharedPointer<Part> old_part = m_parts[part->name()];
    m_parts.remove(old_part->name());

    if (m_models.contains(part->rootMesh()->name())) m_models.remove(part->rootMesh()->name());

    for (auto& model : part->subMeshes())
        if (m_models.contains(model->name())) m_models.remove(model->name());

    emit partRemoved(old_part);

    return true;
}

bool SessionManager::removePart(QString name) {
    if (!m_parts.contains(name)) return false;

    // Keep the part around for a second so we can emit a removed signal. That way, any object that wants to
    // perform some finals operations on the part can still do so.
    QSharedPointer<Part> old_part = m_parts[name];
    m_parts.remove(name);

    emit partRemoved(old_part);

    return true;
}

void SessionManager::clearParts() {
    m_parts.clear();

    emit partsCleared();
}

fifojson SessionManager::partsJson() const {
    fifojson session_json = fifojson::object();
    for (QSharedPointer<Part> curr_part : m_parts) {
        fifojson part_json = fifojson::object();

        part_json[Constants::Settings::Session::kFile]             = curr_part->rootMesh()->path().split("/").back();
        part_json[Constants::Settings::Session::kMeshType]         = static_cast<int>(curr_part->rootMesh()->type());
        part_json[Constants::Settings::Session::kModifierEnabled]  = curr_part->modifierEnabled();
        part_json[Constants::Settings::Session::kVisible]          = curr_part->isVisible();
        part_json[Constants::Settings::Session::kGenType]          = static_cast<int>(curr_part->rootMesh()->genType());
        part_json[Constants::Settings::Session::kOrgDims]["x"]     = curr_part->rootMesh()->originalDimensions().x;
        part_json[Constants::Settings::Session::kOrgDims]["y"]     = curr_part->rootMesh()->originalDimensions().y;
        part_json[Constants::Settings::Session::kOrgDims]["z"]     = curr_part->rootMesh()->originalDimensions().z;
        part_json[Constants::Settings::Session::kTransforms]       = curr_part->rootMesh()->transformations();
        part_json[Constants::Settings::Session::kTransform]        = curr_part->rootMesh()->transformation();
        part_json[Constants::Settings::Session::kAlignedTransform] = curr_part->rootMesh()->alignmentTransformation();
        part_json[Constants::Settings::Session::kSourceOrigin]     = curr_part->rootMesh()->sourceOrigin();
        const auto source_dims                                     = curr_part->rootMesh()->sourceDimensions();
        part_json[Constants::Settings::Session::kSourceDims]["x"]  = source_dims.x;
        part_json[Constants::Settings::Session::kSourceDims]["y"]  = source_dims.y;
        part_json[Constants::Settings::Session::kSourceDims]["z"]  = source_dims.z;
        if (curr_part->rootMesh()->genType() == MeshGeneratorType::kBoolean) {
            auto& geometry       = part_json[Constants::Settings::Session::kGeometry];
            geometry["vertices"] = fifojson::array();
            geometry["faces"]    = fifojson::array();
            for (const auto& vertex : curr_part->rootMesh()->sourceVertices())
                geometry["vertices"].push_back(vertex.location);
            for (const auto& face : curr_part->rootMesh()->sourceFaces())
                geometry["faces"].push_back({face.vertex_index[0], face.vertex_index[1], face.vertex_index[2]});
        }
        if (!curr_part->parent().isNull()) {
            part_json[Constants::Settings::Session::kParent] = curr_part->parent()->name();
        }

        session_json[Constants::Settings::Session::kParts][curr_part->name().toStdString()] = part_json;
    }

    return session_json;
}

bool SessionManager::loadPartsJson(fifojson j) {
    QMap<QString, QSharedPointer<Part>> loaded_parts;
    QList<QSharedPointer<Part>> loaded_objects;
    for (auto it : j[Constants::Settings::Session::kParts].items()) {
        // Get mesh information
        QString name               = QString::fromStdString(it.key());
        MeshType mesh_type         = it.value()[Constants::Settings::Session::kMeshType];
        MeshGeneratorType gen_type = it.value()[Constants::Settings::Session::kGenType];
        const auto& dims           = it.value().contains(Constants::Settings::Session::kSourceDims)
                                         ? it.value()[Constants::Settings::Session::kSourceDims]
                                         : it.value()[Constants::Settings::Session::kOrgDims];
        Distance3D org_dims(dims["x"], dims["y"], dims["z"]);
        auto mtrxesArray = it.value()[Constants::Settings::Session::kTransforms];

        QVector<QMatrix4x4> mtrxes;
        if (mtrxesArray.size() == 0) {
            QMatrix4x4 mtrx = it.value()[Constants::Settings::Session::kTransform];
            mtrxes.append(mtrx);
        }
        else {
            for (const auto& matrix : mtrxesArray) {
                QMatrix4x4 mx = matrix;
                mtrxes.append(mx);
            }
        }

        auto add_loaded_part = [&](QSharedPointer<MeshBase> mesh) {
            if (it.value().contains(Constants::Settings::Session::kAlignedTransform)) {
                QMatrix4x4 aligned = it.value()[Constants::Settings::Session::kAlignedTransform];
                if (it.value().contains(Constants::Settings::Session::kSourceOrigin)) {
                    QVector3D saved_origin = it.value()[Constants::Settings::Session::kSourceOrigin];
                    // Alignment acts on centered vertices. Compensate in source space, before any rotation or scale.
                    aligned.translate(mesh->sourceOrigin() - saved_origin);
                }
                QMatrix4x4 current = it.value()[Constants::Settings::Session::kTransform];
                mesh->restoreTransformation(aligned, current, mtrxes);
            }
            else { mesh->setTransformations(mtrxes); }
            mesh->setType(mesh_type);
            mesh->setName(name);
            auto part = QSharedPointer<Part>::create(mesh, QString(), mesh_type);
            part->setModifierEnabled(it.value().value(Constants::Settings::Session::kModifierEnabled, true));
            part->setVisible(it.value().value(Constants::Settings::Session::kVisible, true));
            addPart(part, false);
            if (!loaded_parts.contains(name)) loaded_parts[name] = part;
            loaded_objects.append(part);
        };

        switch (gen_type) {
            case kBoolean: {
                const auto& geometry = it.value()[Constants::Settings::Session::kGeometry];
                QVector<MeshVertex> vertices;
                QVector<MeshFace> faces;
                for (const auto& location : geometry["vertices"])
                    vertices.append(MeshVertex(location.get<QVector3D>()));
                for (const auto& triangle : geometry["faces"]) {
                    MeshFace face;
                    for (int i = 0; i < 3; ++i) face.vertex_index[i] = triangle[i].get<int>();
                    faces.append(face);
                }
                auto mesh =
                    QSharedPointer<ClosedMesh>::create(ClosedMesh::PolyhedronFromVerticesAndFaces(vertices, faces));
                mesh->setGenType(MeshGeneratorType::kBoolean);
                add_loaded_part(mesh);
                break;
            }
            case kNone:  // Not generated, so load from file
            {
                QString filename = QString::fromStdString(it.value()[Constants::Settings::Session::kFile]);

                if (m_models.contains(filename))  // Allready have this model data
                {
                    auto data = m_models.value(filename);
                    auto meshes =
                        MeshLoader::LoadMeshes(filename, mesh_type, mtrxes[0], Distance(mm), data.model, data.size);
                    for (auto mesh_data : meshes) { add_loaded_part(mesh_data.mesh); }
                }
                break;
            }
            case kRectangularBox: {
                add_loaded_part(
                    QSharedPointer<ClosedMesh>::create(MeshFactory::CreateBoxMesh(org_dims.x, org_dims.y, org_dims.z)));
                break;
            }
            case kTriangularPyramid: {
                add_loaded_part(QSharedPointer<ClosedMesh>::create(MeshFactory::CreateTriaglePyramidMesh(org_dims.y)));
                break;
            }
            case kHexagonalPrism: {
                add_loaded_part(QSharedPointer<ClosedMesh>::create(
                    MeshFactory::CreateHexagonalPrismMesh(org_dims.x / 2.0, org_dims.z)));
                break;
            }
            case kCylinder: {
                add_loaded_part(
                    QSharedPointer<ClosedMesh>::create(MeshFactory::CreateCylinderMesh(org_dims.y, org_dims.z)));
                break;
            }
            case kCone: {
                add_loaded_part(
                    QSharedPointer<ClosedMesh>::create(MeshFactory::CreateConeMesh(org_dims.y, org_dims.z)));
                break;
            }
            case kOpenTopBox:
            case kDefaultSettingRegion: {
                add_loaded_part(QSharedPointer<OpenMesh>::create(
                    MeshFactory::CreateOpenTopBoxMesh(org_dims.x, org_dims.y, org_dims.z)));
                break;
            }
        };
    }

    // Resolve names within this import after all parts exist, including any names changed to avoid collisions.
    for (auto it : j[Constants::Settings::Session::kParts].items()) {
        auto part        = loaded_parts.value(QString::fromStdString(it.key()));
        auto parent_name = it.value().find(Constants::Settings::Session::kParent);
        if (part.isNull() || parent_name == it.value().end() || !parent_name->is_string()) continue;
        auto parent = loaded_parts.value(QString::fromStdString(parent_name->get<std::string>()));
        if (parent.isNull()) continue;

        auto ancestor = parent;
        while (!ancestor.isNull() && ancestor != part) { ancestor = ancestor->parent(); }
        if (ancestor == part) continue;
        parent->adoptChild(part);
    }

    QList<QSharedPointer<Part>> root_parts;
    for (auto part : loaded_objects) {
        if (part->parent().isNull()) root_parts.append(part);
    }
    emit totalPartsInProject(root_parts.size());
    for (auto part : root_parts) emit partAdded(part);

    return true;
}

bool SessionManager::isBuildMode() {
    for (auto part : m_parts) {
        if (part->getMeshType() == MeshType::kBuild) return true;
    }

    return false;
}

bool SessionManager::doSlice() {
    try {
        WriterBase::layerNumber(GSM->getGlobal(), 0);
    } catch (const std::invalid_argument& error) {
        const QString message = QString::fromUtf8(error.what());
        Diagnostics::logLine(message);
        emit forwardStatusUpdate(message);
        return false;
    }
    const GcodeSyntax syntax = GSM->getGlobal()->setting<GcodeSyntax>(PRS::MachineSetup::kSyntax);
    const SlicingMode type   = static_cast<SlicingMode>(GSM->getGlobal()->setting<int>(PS::Slicing::kSlicingMode));
    if (type == SlicingMode::kCylindrical && !supportsCylindricalSlicing(syntax)) {
        const QString message = "Cylindrical slicing requires Printer > Machine Setup > Syntax to be Arc Specialties.";
        qWarning() << message;
        emit forwardStatusUpdate(message);
        return false;
    }

    if (type == SlicingMode::kCylindrical &&
        GSM->getGlobal()->setting<CylindricalPathPattern>(PS::Slicing::kCylindricalPathPattern) ==
            CylindricalPathPattern::kHelical) {
        QList<QSharedPointer<SettingsBase>> settings_to_check {GSM->getGlobal()};
        for (const auto& part : m_parts) {
            if (part->getMeshType() != MeshType::kBuild) continue;
            auto settings = QSharedPointer<SettingsBase>::create(*GSM->getGlobal());
            settings->populate(part->getSb());
            settings_to_check.append(settings);
        }
        for (const auto& settings : settings_to_check) {
            const QList<QPair<QString, bool>> speeds {
                {PS::Perimeter::kSpeed, settings->setting<int>(PS::Helical::kHelicalPerimeterRevolutions) > 0},
                {PS::Inset::kSpeed, settings->setting<int>(PS::Helical::kHelicalInsetRevolutions) > 0},
                {PS::Infill::kSpeed, true}};
            for (const auto& [key, enabled] : speeds) {
                if (!enabled || settings->setting<Velocity>(key) > 0) continue;
                const QString display = QString::fromStdString(GSM->getMaster()
                                                                   ->json()
                                                                   .at(key.toStdString())
                                                                   .at(Constants::Settings::Master::kDisplay)
                                                                   .get<std::string>());
                const QString message = display + " must be greater than zero for Helical slicing.";
                Diagnostics::logLine(message);
                emit forwardStatusUpdate(message);
                return false;
            }
        }
    }

    // check current syntax for file suffix that needs to be output
    tempGcodeFile = defaultGcodeFile + GcodeMetaList::SyntaxToMetaHash[(int)syntax].m_file_suffix;

    m_sensor_files_generated = GSM->getGlobal()->setting<bool>(PS::LaserScanner::kLaserScanner);

    if (m_ast.isNull())
        this->changeSlicer(type);
    else {
        // See if it has changed
        if (m_slicing_mode != type)
            this->changeSlicer(type);
        else
            m_ast->setGcodeOutput(tempGcodeFile);
    }

    // Request new information about the parts to be sliced.
    emit requestTransformationUpdate();

    emit startSlice();

    return true;
}

QVector<GcodeLayer> SessionManager::layerPrograms() const {
    return m_ast ? m_ast->layerPrograms() : QVector<GcodeLayer>();
}

bool SessionManager::requiresWeldScheduleFile() const {
    return m_ast && m_ast->requiresWeldScheduleFile();
}

bool SessionManager::sliceComplete() {
    Diagnostics::logLine(QString("SessionManager slice complete: %1").arg(tempGcodeFile));
    emit forwardSliceComplete(tempGcodeFile, true);
    return true;
}

void SessionManager::forwardDialogUpdate(StatusUpdateStepType type, int completedPercentage) {
    emit updateDialog(type, completedPercentage);
}

void SessionManager::cancelSlice() {
    m_ast->setCancel();
}

void SessionManager::setCopiedPart(QSharedPointer<Part> part) {
    m_copied_part = part;
}

void SessionManager::pastePart() {
    QSharedPointer<Part> new_copy = QSharedPointer<Part>(new Part(*m_copied_part));
    // reset transforms so that part matches it's original as loaded (graphical manipulations still apply)
    new_copy->setTransformation(QMatrix4x4());

    QString name     = new_copy->name();
    QString org_name = name = name.left(name.lastIndexOf('_'));
    uint count              = 1;

    // Try to find a name for this part.
    while (m_parts.contains(name)) {
        name = org_name + "_" + QString::number(count);
        count++;
    }
    new_copy->rootMesh()->setName(name);

    m_load_mutex.lock();
    m_parts.insert(name, new_copy);
    emit partAdded(new_copy);
    m_load_mutex.unlock();
}

qint64 SessionManager::getSliceTimeElapsed() {
    if (m_ast.isNull()) { return 0; }

    return m_ast->getTimeElapsed();
}

bool SessionManager::changeSlicer(SlicingMode type) {
    // Disconnect the signals from the AST.
    QObject::disconnect(this, &SessionManager::startSlice, nullptr, nullptr);
    // Reset the AST with a new slicer.
    switch (type) {
        case SlicingMode::kPlanar:
            m_ast.reset(new PlanarSlicer(tempGcodeFile));
            break;
        case SlicingMode::kImage:
            m_ast.reset(new ImageSlicer(tempGcodeFile));
            break;
        case SlicingMode::kCylindrical:
            m_ast.reset(new CylindricalSlicer(tempGcodeFile));
            break;
        default:
            qWarning() << "Unknown slicing mode requested. Falling back to Planar slicer.";
            m_ast.reset(new PlanarSlicer(tempGcodeFile));
            type = SlicingMode::kPlanar;
            break;
    }

    m_slicing_mode = type;

    // Reset part steps
    for (QSharedPointer<Part> part : m_parts) { part->clearSteps(); }

    // Reconnect the signal to the AST.
    QObject::connect(this, &SessionManager::startSlice, m_ast.get(), &AbstractSlicingThread::doSlice);
    connect(m_ast.get(), &AbstractSlicingThread::statusUpdate, this, &SessionManager::forwardDialogUpdate);
    connect(m_ast.get(), &AbstractSlicingThread::statusMessage, this, &SessionManager::forwardStatusUpdate);
    connect(m_ast.get(), &AbstractSlicingThread::sliceComplete, this, &SessionManager::sliceComplete);
    connect(m_ast.get(), &AbstractSlicingThread::sliceFailed, this, &SessionManager::sliceFailed);
    connect(m_ast.get(), &AbstractSlicingThread::sliceFailed, this, &SessionManager::forwardStatusUpdate);
    return true;
}

SessionLoader* SessionManager::saveSession(QString path, bool shouldTrack, bool notifyOnSuccess) {
    // Request an update.
    emit requestTransformationUpdate();

    SessionLoader* loader = new SessionLoader(path, true);
    connect(loader, &SessionLoader::finished, loader, &SessionLoader::deleteLater);
    if (notifyOnSuccess)
        connect(loader, &SessionLoader::saveSucceeded, this, [this, path]() { emit sessionSaved(path); });

    loader->start();
    m_file = path;

    if (shouldTrack) {
        setMostRecentProjectLocation(QFileInfo(path).absolutePath());
        addRecentProjectFile(path);
    }

    return loader;
}

SessionLoader* SessionManager::loadSession(bool shouldDelete, QString path, bool promptForSettingsUpdate) {
    // Clear out old data if necessary.
    if (shouldDelete) {
        for (model_data file : m_models) free(file.model);

        m_parts.clear();
        emit partsCleared();

        m_models.clear();
    }

    GSM->clearGlobal();

    // m_should_shift = shouldShift;

    SessionLoader* loader = new SessionLoader(path, false);
    QString filename =
        QString::fromStdString(Constants::Settings::Session::Files::kGlobal) + " in project file: " + path + " ";
    fifojson settings = loader->getSettingsFromZip();
    int result        = GSM->checkVersion(
        filename, settings,
        promptForSettingsUpdate ? SettingsVersionUpdateMode::kGuiPrompt : SettingsVersionUpdateMode::kAutoUpdate);
    if (result == 1) loader->updateSettingsJson(settings, promptForSettingsUpdate);

    if (result >= 0) {
        connect(loader, &SessionLoader::finished, loader, &SessionLoader::deleteLater);
        loader->start();
        m_file = path;
        return loader;
    }

    delete loader;
    return nullptr;
}

QHash<QString, QString> SessionManager::getMostRecentSettingHistory() {
    return m_most_recent_setting_history;
}

void SessionManager::setMostRecentSettingHistory(QString key, QString name) {
    m_most_recent_setting_history[key] = name;
    m_dirty_history                    = true;
}

QString SessionManager::getMostRecentModelLocation() {
    return m_most_recent_model_location;
}

void SessionManager::setMostRecentModelLocation(QString path) {
    m_most_recent_model_location = path;
    m_dirty_history              = true;
}

QString SessionManager::getMostRecentProjectLocation() {
    return m_most_recent_project_location;
}

void SessionManager::setMostRecentProjectLocation(QString path) {
    m_most_recent_project_location = path;
    m_dirty_history                = true;
}

QString SessionManager::getMostRecentGcodeLocation() {
    return m_most_recent_gcode_location;
}

void SessionManager::setMostRecentGcodeLocation(QString path) {
    m_most_recent_gcode_location = path;
    m_dirty_history              = true;
}

QString SessionManager::getMostRecentSettingFolderLocation() {
    return m_most_recent_setting_folder_location;
}

void SessionManager::setMostRecentSettingFolderLocation(QString path) {
    m_most_recent_setting_folder_location = path;
    m_dirty_history                       = true;
}

QString SessionManager::getMostRecentLayerBarSettingFolderLocation() {
    return m_most_recent_layer_bar_setting_folder_location;
}

void SessionManager::setMostRecentLayerBarSettingFolderLocation(QString path) {
    m_most_recent_layer_bar_setting_folder_location = path;
    m_dirty_history                                 = true;
}
bool SessionManager::sensorFilesGenerated() {
    return m_sensor_files_generated;
}

QString SessionManager::getMostRecentHTTPConfig() {
    return m_most_recent_http_config;
}

void SessionManager::setMostRecentHTTPConfig(QString config) {
    m_most_recent_http_config = config;
}

QStringList SessionManager::getRecentProjectFiles() const {
    return m_recent_project_files;
}

QStringList SessionManager::getRecentModelFiles() const {
    return m_recent_model_files;
}

void SessionManager::addRecentProjectFile(QString path) {
    if (!hasSuffix(path, {"s2p"})) return;

    addRecentFile(m_recent_project_files, path);
    m_dirty_history = true;
}

void SessionManager::addRecentModelFile(QString path, MeshType mt) {
    if (mt != MeshType::kBuild || !hasSuffix(path, {"stl", "3mf", "obj", "amf", "step", "stp"})) return;

    addRecentFile(m_recent_model_files, path);
    m_dirty_history = true;
}

void SessionManager::removeRecentFile(QString path) {
    path = absoluteFilePath(path);

    const bool removed_project = m_recent_project_files.removeAll(path) > 0;
    const bool removed_model   = m_recent_model_files.removeAll(path) > 0;
    if (removed_project || removed_model) m_dirty_history = true;
}

void SessionManager::clearRecentFiles() {
    if (m_recent_project_files.isEmpty() && m_recent_model_files.isEmpty()) return;

    m_recent_project_files.clear();
    m_recent_model_files.clear();
    m_dirty_history = true;
}

void SessionManager::setDefaultGcodeDir(QString dir) {
    defaultGcodeFile = dir + "\\gcode_output";
}
}  // namespace ORNL
