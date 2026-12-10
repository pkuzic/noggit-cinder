// This file is part of Noggit3, licensed under GNU General Public License (version 3).
#include <noggit/mods/ModWorldPanel.hpp>
#include <noggit/MapView.h>
#include <noggit/ui/windows/noggitWindow/NoggitWindow.hpp>

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDockWidget>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace Noggit::Mods
{
  namespace
  {
    QString toneBadgeStyle(std::string const& tone)
    {
      if (tone == "ok" || tone == "add")
        return "background:#1e4620;color:#b9f6ca;border:1px solid #2e7d32;padding:2px 6px;border-radius:3px;";
      if (tone == "warn" || tone == "edit")
        return "background:#4a3510;color:#ffe082;border:1px solid #a16f18;padding:2px 6px;border-radius:3px;";
      if (tone == "err" || tone == "del")
        return "background:#4e1818;color:#ffbdbd;border:1px solid #962b2b;padding:2px 6px;border-radius:3px;";
      if (tone == "path")
        return "background:#14384e;color:#b3e5fc;border:1px solid #1e6b99;padding:2px 6px;border-radius:3px;";
      return "background:#2a2a2a;color:#cfcfcf;border:1px solid #444;padding:2px 6px;border-radius:3px;";
    }

    QColor itemTint(std::string const& tone)
    {
      if (tone == "add") return QColor(140, 235, 160);
      if (tone == "edit") return QColor(255, 220, 120);
      if (tone == "del") return QColor(255, 145, 145);
      if (tone == "path") return QColor(145, 220, 255);
      return QColor();
    }
  }

  // A mod's label is plain text: "Save & Verify" must not turn into a mnemonic ("Save Verify" with V underlined).
  static QString plainLabel(std::string const& text)
  {
    return QString::fromStdString(text).replace(QLatin1Char('&'), QStringLiteral("&&"));
  }

  ModWorldPanel::ModWorldPanel(QString const& object_name, ActionCallback on_action, QWidget* parent)
    : QWidget(parent)
    , _object_name(object_name)
    , _on_action(std::move(on_action))
  {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    _status_label = new QLabel("...", this);
    _status_label->setWordWrap(true);
    _status_label->setStyleSheet(toneBadgeStyle("muted"));
    root->addWidget(_status_label);

    _banner_label = new QLabel(this);
    _banner_label->setWordWrap(true);
    _banner_label->hide();
    root->addWidget(_banner_label);

    _toolbar_holder = new QWidget(this);
    auto* tb_lay = new QHBoxLayout(_toolbar_holder);
    tb_lay->setContentsMargins(0, 0, 0, 0);
    tb_lay->setSpacing(4);
    root->addWidget(_toolbar_holder);

    _tabs = new QTabWidget(this);
    root->addWidget(_tabs, 1);
  }

  ModWorldPanel::~ModWorldPanel()
  {
    detach();
  }

  void ModWorldPanel::attachTo(MapView* view)
  {
    if (!view || !view->mainWindow())
      return;
    if (_dock)
      return;

    _dock = new QDockWidget("Everwood World Editor", view);
    _dock->setObjectName(_object_name);
    _dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    _dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    _dock->setWidget(this);
    view->mainWindow()->addDockWidget(Qt::RightDockWidgetArea, _dock);
    _dock->setFloating(true);
    _dock->resize(460, 780);
    _dock->hide();

    connect(view, &QObject::destroyed, _dock.data(), [this]
    {
      detach();
    });
  }

  void ModWorldPanel::detach()
  {
    if (_dock)
    {
      QDockWidget* d = _dock.data();
      _dock.clear();
      if (parentWidget() == d)
        setParent(nullptr);
      d->deleteLater();
    }
  }

  void ModWorldPanel::setPanelVisible(bool visible)
  {
    if (!_dock)
      return;
    if (visible)
    {
      _dock->show();
      _dock->raise();
    }
    else
    {
      _dock->hide();
    }
  }

  bool ModWorldPanel::isPanelVisible() const
  {
    return _dock && _dock->isVisible();
  }

  PanelActionEvent ModWorldPanel::snapshotEvent(std::string const& action, std::string const& item) const
  {
    PanelActionEvent ev;
    ev.action = action;
    ev.item = item;
    for (auto it = _string_values.cbegin(); it != _string_values.cend(); ++it)
      ev.values[it.key().toStdString()] = it.value().toStdString();
    for (auto it = _bool_values.cbegin(); it != _bool_values.cend(); ++it)
      ev.bools[it.key().toStdString()] = it.value();
    return ev;
  }

  void ModWorldPanel::dispatchAction(std::string const& action, std::string const& item)
  {
    if (_rebuilding || !_on_action || action.empty())
      return;
    PanelActionEvent ev = snapshotEvent(action, item);
    _on_action(ev);
  }

  QWidget* ModWorldPanel::buildButtonWidget(PanelButton const& b)
  {
    if (b.type == "checkbox")
    {
      auto* cb = new QCheckBox(plainLabel(b.label), this);
      cb->setChecked(b.checked);
      cb->setEnabled(b.enabled);
      QString key = QString::fromStdString(b.id);
      _bool_values[key] = b.checked;
      connect(cb, &QCheckBox::toggled, this, [this, id = b.id, key](bool on)
      {
        _bool_values[key] = on;
        dispatchAction(id);
      });
      return cb;
    }

    auto* btn = new QPushButton(plainLabel(b.label), this);
    btn->setEnabled(b.enabled);
    if (b.type == "toggle")
    {
      btn->setCheckable(true);
      btn->setChecked(b.checked);
    }
    if (b.primary)
      btn->setStyleSheet("font-weight:bold;");
    else if (b.danger)
      btn->setStyleSheet("color:#ff9e9e;");
    connect(btn, &QPushButton::clicked, this, [this, id = b.id]
    {
      dispatchAction(id);
    });
    return btn;
  }

  QWidget* ModWorldPanel::buildSectionWidget(PanelSection const& sec)
  {
    if (sec.type == "heading")
    {
      auto* lbl = new QLabel(QString::fromStdString(sec.text), this);
      lbl->setStyleSheet("font-weight:bold;padding-top:4px;");
      lbl->setWordWrap(true);
      return lbl;
    }
    if (sec.type == "text")
    {
      auto* lbl = new QLabel(QString::fromStdString(sec.text), this);
      lbl->setWordWrap(true);
      if (sec.muted)
        lbl->setStyleSheet("color:#a8a8a8;");
      else if (!sec.tone.empty())
        lbl->setStyleSheet(toneBadgeStyle(sec.tone));
      return lbl;
    }
    if (sec.type == "row")
    {
      auto* box = new QWidget(this);
      auto* h = new QHBoxLayout(box);
      h->setContentsMargins(0, 0, 0, 0);
      h->setSpacing(4);
      for (auto const& b : sec.items)
        h->addWidget(buildButtonWidget(b));
      h->addStretch(1);
      return box;
    }
    if (sec.type == "inputs")
    {
      auto* frame = new QFrame(this);
      auto* form = new QFormLayout(frame);
      form->setContentsMargins(2, 2, 2, 2);
      form->setSpacing(4);
      form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

      for (auto const& f : sec.fields)
      {
        QString key = QString::fromStdString(f.id);
        if (f.kind == "checkbox")
        {
          auto* cb = new QCheckBox(frame);
          cb->setChecked(f.checked);
          _bool_values[key] = f.checked;
          connect(cb, &QCheckBox::toggled, this, [this, key](bool on) { _bool_values[key] = on; });
          form->addRow(plainLabel(f.label), cb);
        }
        else if (f.kind == "select")
        {
          auto* combo = new QComboBox(frame);
          int cur_idx = 0;
          for (std::size_t i = 0; i < f.options.size(); ++i)
          {
            combo->addItem(QString::fromStdString(f.options[i].label), QString::fromStdString(f.options[i].value));
            if (f.options[i].value == f.value)
              cur_idx = static_cast<int>(i);
          }
          combo->setCurrentIndex(cur_idx);
          _string_values[key] = combo->currentData().toString();
          connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, combo, key](int)
          {
            _string_values[key] = combo->currentData().toString();
          });
          form->addRow(plainLabel(f.label), combo);
        }
        else
        {
          auto* edit = new QLineEdit(frame);
          if (f.kind == "secret")
            edit->setEchoMode(QLineEdit::Password);
          if (!f.placeholder.empty())
            edit->setPlaceholderText(QString::fromStdString(f.placeholder));
          QString val = QString::fromStdString(f.value);
          edit->setText(val);
          _string_values[key] = val;
          connect(edit, &QLineEdit::textChanged, this, [this, key](QString const& t) { _string_values[key] = t; });
          if (!sec.submit_id.empty())
          {
            connect(edit, &QLineEdit::returnPressed, this, [this, act = sec.submit_id]
            {
              dispatchAction(act);
            });
          }
          form->addRow(plainLabel(f.label), edit);
        }
      }

      if (!sec.submit_id.empty() && !sec.submit_label.empty())
      {
        auto* sub = new QPushButton(plainLabel(sec.submit_label), frame);
        sub->setStyleSheet("font-weight:bold;");
        connect(sub, &QPushButton::clicked, this, [this, act = sec.submit_id] { dispatchAction(act); });
        form->addRow(QString(), sub);
      }
      return frame;
    }
    if (sec.type == "list")
    {
      auto* list = new QListWidget(this);
      list->setMinimumHeight(std::clamp(sec.height, 90, 500));
      list->setMaximumHeight(std::clamp(sec.height + 60, 120, 560));

      if (sec.list_items.empty())
      {
        auto* empty_it = new QListWidgetItem(QString::fromStdString(sec.empty_text.empty() ? "(empty)" : sec.empty_text));
        empty_it->setFlags(Qt::NoItemFlags);
        list->addItem(empty_it);
        return list;
      }

      QListWidgetItem* to_select = nullptr;
      for (auto const& it : sec.list_items)
      {
        QString label = it.badge.empty()
          ? QString::fromStdString(it.text)
          : QString::fromStdString("[" + it.badge + "] " + it.text);
        auto* row = new QListWidgetItem(label);
        row->setData(Qt::UserRole, QString::fromStdString(it.key));
        QColor tint = itemTint(it.tone);
        if (tint.isValid())
          row->setForeground(tint);
        list->addItem(row);
        if (!sec.selected.empty() && it.key == sec.selected)
          to_select = row;
      }
      if (to_select)
      {
        QSignalBlocker block(list);
        list->setCurrentItem(to_select);
      }

      if (!sec.action_id.empty())
      {
        connect(list, &QListWidget::itemClicked, this, [this, act = sec.action_id](QListWidgetItem* item)
        {
          if (!item || !(item->flags() & Qt::ItemIsSelectable))
            return;
          dispatchAction(act, item->data(Qt::UserRole).toString().toStdString());
        });
      }
      if (!sec.double_click_id.empty())
      {
        connect(list, &QListWidget::itemDoubleClicked, this, [this, act = sec.double_click_id](QListWidgetItem* item)
        {
          if (!item || !(item->flags() & Qt::ItemIsSelectable))
            return;
          dispatchAction(act, item->data(Qt::UserRole).toString().toStdString());
        });
      }
      return list;
    }

    return new QWidget(this);
  }

  void ModWorldPanel::setState(PanelState const& state)
  {
    _rebuilding = true;
    if (_dock && !state.title.empty())
      _dock->setWindowTitle(QString::fromStdString(state.title));

    _status_label->setText(QString::fromStdString(state.status_text));
    _status_label->setStyleSheet(toneBadgeStyle(state.status_tone));

    if (state.banner_text.empty())
    {
      _banner_label->hide();
    }
    else
    {
      _banner_label->setText(QString::fromStdString(state.banner_text));
      _banner_label->setStyleSheet(toneBadgeStyle(state.banner_tone.empty() ? "warn" : state.banner_tone));
      _banner_label->show();
    }

    // Clear and rebuild toolbar items.
    if (auto* lay = _toolbar_holder->layout())
    {
      while (QLayoutItem* item = lay->takeAt(0))
      {
        if (QWidget* w = item->widget())
          w->deleteLater();
        delete item;
      }
      auto* h = static_cast<QHBoxLayout*>(lay);
      for (auto const& b : state.toolbar)
        h->addWidget(buildButtonWidget(b));
      h->addStretch(1);
    }

    // Preserve active tab id across rebuild unless Lua asked to switch.
    QString prev_tab_id;
    int prev_idx = _tabs->currentIndex();
    if (prev_idx >= 0 && prev_idx < static_cast<int>(_tab_ids.size()))
      prev_tab_id = QString::fromStdString(_tab_ids[prev_idx]);

    QSignalBlocker block_tabs(_tabs);
    while (_tabs->count() > 0)
    {
      QWidget* page = _tabs->widget(0);
      _tabs->removeTab(0);
      page->deleteLater();
    }
    _tab_ids.clear();

    int restore_idx = 0;
    for (std::size_t i = 0; i < state.tabs.size(); ++i)
    {
      auto const& tab = state.tabs[i];
      auto* scroll = new QScrollArea(_tabs);
      scroll->setWidgetResizable(true);
      scroll->setFrameShape(QFrame::NoFrame);
      auto* body = new QWidget(scroll);
      auto* v = new QVBoxLayout(body);
      v->setContentsMargins(4, 4, 4, 4);
      v->setSpacing(6);
      for (auto const& sec : tab.sections)
        v->addWidget(buildSectionWidget(sec));
      v->addStretch(1);
      scroll->setWidget(body);

      _tabs->addTab(scroll, plainLabel(tab.label));
      _tab_ids.push_back(tab.id);

      if (!state.switch_tab.empty() && tab.id == state.switch_tab)
        restore_idx = static_cast<int>(i);
      else if (state.switch_tab.empty() && !prev_tab_id.isEmpty() && QString::fromStdString(tab.id) == prev_tab_id)
        restore_idx = static_cast<int>(i);
    }
    if (_tabs->count() > 0)
      _tabs->setCurrentIndex(std::clamp(restore_idx, 0, _tabs->count() - 1));

    _rebuilding = false;
  }
}
