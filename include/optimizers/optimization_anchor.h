#pragma once

#include <qsharedpointer.h>

#include "geometry/plane.h"
#include "geometry/point.h"

namespace ORNL {
class SettingsBase;

namespace OptimizationAnchor {
//! \brief Custom locations applicable to the selected slicing workflow.
struct CustomLocations {
    bool island;
    bool path;
    bool point;
    bool second_point;

    bool any() const {
        return island || path || point;
    }
};

//! \brief Returns which configured anchors can be visualized for these effective settings.
CustomLocations customLocations(const QSharedPointer<SettingsBase>& sb);

//! \brief Returns the custom island-order anchor in the flattened optimization frame.
Point customIslandOrderPoint(const QSharedPointer<SettingsBase>& sb, const Plane& slicing_plane,
                             const Point& optimization_shift);

//! \brief Returns the custom path-order anchor in the flattened optimization frame.
Point customPathOrderPoint(const QSharedPointer<SettingsBase>& sb, const Plane& slicing_plane,
                           const Point& optimization_shift);

//! \brief Returns the custom point-order anchor in the flattened optimization frame.
Point customPointOrderPoint(const QSharedPointer<SettingsBase>& sb, const Plane& slicing_plane,
                            const Point& optimization_shift);
}  // namespace OptimizationAnchor
}  // namespace ORNL
