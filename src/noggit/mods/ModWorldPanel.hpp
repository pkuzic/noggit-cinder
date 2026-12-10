// This file is part of Noggit3, licensed under GNU General Public License (version 3).
// Dockable Qt panel driven by Lua mods with `world_overlay` permission (API >= 4).
#pragma once

#include <QtCore/QMap>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtWidgets/QWidget>

#include <functional>
#include <map>
#include <string>
#include <vector>

class MapView;
class QDockWidget;
class QLabel;
class QTabWidget;
class QVBoxLayout;

namespace Noggit::Mods
{
  struct PanelItem
  {
    std::string key;
    std::string text;
    std::string badge;
    std::string tone;
  };

  struct PanelOption
  {
    std::string value;
    std::string label;
  };

  struct PanelField
  {
    std::string id;
    std::string label;
    std::string kind = "text"; // "text" | "secret" | "checkbox" | "select"
    std::string value;
    bool checked = false;
    std::string placeholder;
    std::vector<PanelOption> options;
  };

  struct PanelButton
  {
    std::string id;
    std::string label;
    std::string type = "button"; // "button" | "toggle" | "checkbox"
    bool checked = false;
    bool enabled = true;
    bool primary = false;
    bool danger = false;
  };

  struct PanelSection
  {
    std::string type; // "text" | "heading" | "row" | "inputs" | "list"
    std::string id;
    std::string text;
    std::string tone;
    bool muted = false;
    std::vector<PanelButton> items;
    std::vector<PanelField> fields;
    std::string submit_id;
    std::string submit_label;
    std::string action_id;
    std::string double_click_id;
    std::string selected;
    std::string empty_text;
    int height = 220;
    std::vector<PanelItem> list_items;
  };

  struct PanelTab
  {
    std::string id;
    std::string label;
    std::vector<PanelSection> sections;
  };

  struct PanelState
  {
    std::string title = "World Editor";
    std::string status_text;
    std::string status_tone;
    std::string banner_text;
    std::string banner_tone;
    std::vector<PanelButton> toolbar;
    std::vector<PanelTab> tabs;
    std::string switch_tab;
  };

  struct PanelActionEvent
  {
    std::string action;
    std::string item;
    std::map<std::string, std::string> values;
    std::map<std::string, bool> bools;
  };

  class ModWorldPanel : public QWidget
  {
    Q_OBJECT

  public:
    using ActionCallback = std::function<void(PanelActionEvent const&)>;

    explicit ModWorldPanel(QString const& object_name, ActionCallback on_action, QWidget* parent = nullptr);
    ~ModWorldPanel() override;

    void attachTo(MapView* view);
    void detach();
    void setPanelVisible(bool visible);
    bool isPanelVisible() const;
    void setState(PanelState const& state);

  private:
    QWidget* buildButtonWidget(PanelButton const& b);
    QWidget* buildSectionWidget(PanelSection const& sec);
    void dispatchAction(std::string const& action, std::string const& item = {});
    PanelActionEvent snapshotEvent(std::string const& action, std::string const& item) const;

    QString _object_name;
    ActionCallback _on_action;
    QPointer<QDockWidget> _dock;
    QLabel* _status_label = nullptr;
    QLabel* _banner_label = nullptr;
    QWidget* _toolbar_holder = nullptr;
    QTabWidget* _tabs = nullptr;
    std::vector<std::string> _tab_ids;
    QMap<QString, QString> _string_values;
    QMap<QString, bool> _bool_values;
    bool _rebuilding = false;
  };
}
