// CGAL must be parsed before OpenCASCADE defines its Handle macro.
// clang-format off
#include "threading/mesh_loader.h"
// clang-format on

#include <QCoreApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Interface_Static.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include "geometry/mesh/mesh_base.h"
#include "managers/preferences_manager.h"
#include "managers/session_manager.h"
#include "part/part.h"
#include "test_utils.h"
#include "threading/session_loader.h"

namespace {
bool writeStep(const TopoDS_Shape& shape, const QString& path) {
    Interface_Static::SetCVal("write.step.unit", "MM");
    STEPControl_Writer writer;
    if (writer.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) return false;
    return writer.Write(path.toUtf8().constData()) == IFSelect_RetDone;
}

//! Two closed boxes that share a full face, as in an assembly of touching parts.
TopoDS_Shape touchingBoxes() {
    TopoDS_Compound compound;
    BRep_Builder builder;
    builder.MakeCompound(compound);
    builder.Add(compound, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), gp_Pnt(10, 10, 10)).Shape());
    builder.Add(compound, BRepPrimAPI_MakeBox(gp_Pnt(10, 0, 0), gp_Pnt(20, 10, 10)).Shape());
    return compound;
}

//! A single solid with an internal void, i.e. one solid made of two shells.
TopoDS_Shape boxWithVoid() {
    TopoDS_Shape outer = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), gp_Pnt(30, 30, 30)).Shape();
    TopoDS_Shape inner = BRepPrimAPI_MakeBox(gp_Pnt(10, 10, 10), gp_Pnt(20, 20, 20)).Shape();
    return BRepAlgoAPI_Cut(outer, inner).Shape();
}

bool importsClosed(const TopoDS_Shape& shape, const QTemporaryDir& dir, const QString& name) {
    const QString path = dir.filePath(name);
    if (!ORNL::Testing::expect(writeStep(shape, path), "Failed to write STEP fixture " + name.toStdString()))
        return false;

    const auto meshes = ORNL::MeshLoader::LoadMeshes(path);
    if (!ORNL::Testing::expect(meshes.size() == 1, "Expected one mesh from " + name.toStdString())) return false;

    return ORNL::Testing::expect(meshes.front().mesh->isClosed(),
                                 "Expected " + name.toStdString() + " to import as a closed mesh.");
}
bool placementSurvivesTessellation(const QTemporaryDir& dir) {
    TopoDS_Compound shape;
    BRep_Builder builder;
    builder.MakeCompound(shape);
    builder.Add(shape, BRepPrimAPI_MakeBox(100, 80, 60).Shape());
    builder.Add(shape, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 20, 10), gp_Dir(0, 0, 1)), 5, 20).Shape());
    const QString path = dir.filePath("placement.step");
    if (!writeStep(shape, path)) return false;
    auto session     = ORNL::CSM;
    auto preferences = ORNL::PreferencesManager::getInstance();
    preferences->setStepStlLinearDeflection(1.0);
    QVector<QVector3D> minima, maxima;
    qsizetype original_count = 0;
    for (int i = 0; i < 2; ++i) {
        auto loaded = ORNL::MeshLoader::LoadMeshes(path);
        if (loaded.size() != 1) return false;
        auto mesh      = loaded.first().mesh;
        original_count = mesh->vertices().size();
        if (i == 0)
            session->models()["placement.step"] = {loaded.first().raw_data, loaded.first().size};
        else
            std::free(loaded.first().raw_data);
        QMatrix4x4 aligned;
        aligned.rotate(27, 0, 0, 1);
        aligned.scale(1.2f, 0.8f, 1.1f);
        mesh->setTransformation(aligned);
        QMatrix4x4 current;
        current.translate(200000, 150000, i == 0 ? 60000 : 100000);
        mesh->alignAxis(current);
        mesh->setTransformation(current);
        mesh->setName(i == 0 ? "body" : "settings");
        auto type = i == 0 ? ORNL::MeshType::kBuild : ORNL::MeshType::kSettings;
        mesh->setType(type);
        session->addPart(QSharedPointer<ORNL::Part>::create(mesh, QString(), type), false);
        minima.append(mesh->min().toQVector3D());
        maxima.append(mesh->max().toQVector3D());
    }
    const QString project = dir.filePath("placement.s2p");
    ORNL::SessionLoader saver(project, true);
    saver.run();
    bool passed = true;
    for (double tolerance : {0.001, 1.0, 0.01}) {
        session->clearParts();
        for (auto data : session->models()) std::free(data.model);
        session->models().clear();
        preferences->setStepStlLinearDeflection(tolerance);
        ORNL::SessionLoader loader(project, false);
        loader.run();
        for (int i = 0; i < 2; ++i) {
            auto part = session->getPart(i == 0 ? "body" : "settings");
            if (!ORNL::Testing::expect(!part.isNull(), "Tessellation reload lost a part.")) return false;
            auto mesh = part->rootMesh();
            passed &= ORNL::Testing::expect((mesh->min().toQVector3D() - minima[i]).length() < 2.0f &&
                                                (mesh->max().toQVector3D() - maxima[i]).length() < 2.0f,
                                            "Changing STEP tolerance moved world geometry.");
            if (tolerance == 0.001)
                passed &= ORNL::Testing::expect(mesh->vertices().size() != original_count,
                                                "Placement regression must change the tessellation.");
        }
        // Re-saving must preserve the CAD reference through repeated load/save cycles.
        saver.run();
    }
    session->clearParts();
    for (auto data : session->models()) std::free(data.model);
    session->models().clear();
    preferences->setStepStlLinearDeflection(0.1);
    return passed;
}
}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir dir;
    if (!ORNL::Testing::expect(dir.isValid(), "Failed to create temporary directory.")) return 1;

    bool passed = true;
    passed &= importsClosed(touchingBoxes(), dir, "touching_boxes.step");
    passed &= importsClosed(boxWithVoid(), dir, "box_with_void.step");
    const auto box = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), gp_Pnt(10, 10, 10)).Shape();
    for (const QString& extension : {"STEP", "StEp", "stp", "STP", "StP"})
        passed &= importsClosed(box, dir, "box." + extension);

    passed &= placementSurvivesTessellation(dir);
    if (!passed) return 1;
    std::cout << "STEP import tests passed\n";
    return 0;
}
