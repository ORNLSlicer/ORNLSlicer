#pragma once

#include <QMenu>

#include <qaction.h>
#include <qlist.h>
#include <qpoint.h>
#include <qsharedpointer.h>
#include <qslider.h>
#include <qtmetamacros.h>
#include <qwidget.h>

#include "geometry/mesh/mesh_boolean.h"
#include "widgets/part_widget/model/part_meta_item.h"

namespace ORNL {
/*!
 * \class RightClickMenu
 * \brief displays a contex menu to change a part's settings
 */
class RightClickMenu : public QMenu {
    Q_OBJECT

   public:
    //! \brief Constructor
    //! \param parent: the widget this sits on
    explicit RightClickMenu(QWidget* parent);

    //! \brief displays the contex menu with information on the supplied part as a position
    //! \param pos: where to spawn the menu in global UI coordinates
    //! \param part: the part to display info on. Note: this can be nullptr to show a disabled(grayed out) menu
    //! \param transparency: part's current transparency
    void show(const QPointF& pos, QList<QSharedPointer<PartMetaItem>> items);

   private:
    //! \brief sets up this menu's actions
    void setupActions();

    //! \brief sets up this widget's events
    void setupEvents();

    //! \brief disables actions/ buttons in the menu depending on nullability and mesh type
    void disableActions();

    //! \brief shows object information for the selected part
    void showInfoDialog();

    //! \brief Rebuilds the available parent choices for the current selection.
    void updateParentActions();

    //! \brief Rebuilds subtraction targets for the selected models.
    void updateBooleanActions();
    void runBoolean(MeshBoolean::Operation operation, QSharedPointer<PartMetaItem> target);

    //! \brief actions to display
    QAction* m_info_action;
    QAction* m_switch_to_build_action;
    QAction* m_switch_to_clipper_action;
    QAction* m_switch_to_setting_action;
    QAction* m_switch_to_reference_action;
    QAction* m_show_model_action;
    QAction* m_union_action;
    QAction* m_boolean_status_action;
    QAction* m_lock_part_action;
    QAction* m_set_instances_action;
    QAction* m_reset_transformation_action;
    QAction* m_rename_part_action;
    QAction* m_replace_part_action;
    QAction* m_reload_part_action;
    QAction* m_delete_part_action;
    QAction* m_delete_keep_children_action;
    QAction* m_detach_action;
    QAction* m_enable_modifier_action;
    QAction* m_disable_modifier_action;
    QAction* m_wireframe_action;
    QAction* m_solidwireframe_action;

    //! \brief Menu to hold transparency
    QMenu* m_transparency_menu;
    QMenu* m_parent_menu;
    QMenu* m_subtract_menu;

    //! \brief Slider to transparency (must connect directly to widget not Action)
    QSlider* m_transparency_slider;

    QList<QSharedPointer<PartMetaItem>> m_selected_items;
};
}  // namespace ORNL
