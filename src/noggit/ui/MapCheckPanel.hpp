// This file is part of Noggit3, licensed under GNU General Public License (version 3).
//
// Everwood "Map Check" dock: pick the ADT tiles, run the checks (noggit/everwood/MapCheck), review the findings
// (Jump / Fix / Ignore per row, Fix all shown, Select all shown), the ignore list and the follow-ground option.
// See EVERWOOD-MODE.md "Map Check".
#pragma once

#include <noggit/everwood/MapCheck.hpp>

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QWidget>

#include <array>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

class MapView;
class QCheckBox;
class QComboBox;
class QLineEdit;
class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace Noggit::Ui
{
  // "Objects follow the ground" checkbox, kept in step with every other copy (terrain tools, Map Check panel).
  QCheckBox* makeFollowGroundCheckBox(QWidget* parent);

  // 64 x 64 ADT grid: existing tiles can be picked (click / drag paints; the first cell decides on or off).
  class MapCheckTilePicker : public QWidget
  {
    Q_OBJECT

  public:
    explicit MapCheckTilePicker(QWidget* parent = nullptr);

    void setView(MapView* view);
    bool selected(int x, int z) const { return _sel[size_t(z * 64 + x)]; }
    void setSelected(int x, int z, bool on);
    void clearSelection();
    int count() const;
    std::vector<std::pair<int, int>> selection() const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

  signals:
    void selectionChanged();

  protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;

  private:
    bool cellAt(QPoint p, int& x, int& z) const;
    bool exists(int x, int z) const;
    float cell() const;

    QPointer<MapView> _view;
    std::array<bool, 4096> _sel{};
    bool _dragging = false;
    bool _dragValue = true;
  };

  class MapCheckPanel : public QWidget
  {
    Q_OBJECT

  public:
    explicit MapCheckPanel(MapView* view, QWidget* parent = nullptr);
    ~MapCheckPanel() override;

    // The panel of the open map view (null when none).
    static MapCheckPanel* current();

    // ---- what the buttons do (also the smoke hook)
    void selectTiles(QString const& mode);                 // current | loaded | all | clear
    void setTileSelected(int x, int z, bool on);
    int selectedTileCount() const;
    void runScan();
    void cancelScan();
    bool scanning() const { return _scanning; }
    // Every finding of the last scan (ignored ones included).
    std::vector<MapCheck::Finding> const& findings() const { return _findings; }
    bool isIgnored(MapCheck::Finding const& f) const;
    int shownCount() const;
    // Fix one object: fix < 0 = the default fix of its first finding. Returns false when it is not a finding / not
    // loaded / nothing changed.
    bool fixUid(std::uint32_t uid, int fix, std::string* report = nullptr);
    int fixAllShown();
    int selectAllShown();
    void ignoreUid(std::uint32_t uid, bool ignore);
    void setShowIgnored(bool on);
    void jumpTo(std::uint32_t uid);
    // ---- pair findings (WMO overlap / duplicate WMO), by both uids in either order
    MapCheck::Finding const* findPair(std::uint32_t a, std::uint32_t b) const;
    void ignorePair(std::uint32_t a, std::uint32_t b, bool ignore);
    void jumpToPair(std::uint32_t a, std::uint32_t b);     // camera to the deepest intersection point, both selected
    int selectPair(std::uint32_t a, std::uint32_t b);
    MapCheck::OverlapChecker::Stats const& lastOverlapStats() const { return _lastOverlap; }
    void reloadIgnoreList();
    size_t ignoreCount() const { return _ignore.size(); }
    std::string ignorePath() const { return _ignore.path(); }
    QString summary() const;
    double lastScanSeconds() const { return _lastSeconds; }
    int lastScanTiles() const { return _lastTiles; }
    int lastScanObjects() const { return _lastObjects; }
    // Selection tools (object tool buttons / Edit menu): one undo step.
    int restSelection();
    int alignSelection(int upright = -1);
    void readSettings();                                   // panel widgets -> MapCheck::globalSettings()
    // Set one panel widget (smoke): tolerance | partial (%) | buried | maxtilt | upright (0-2) | <check id> | m2 | wmo
    bool setOption(QString const& key, QString const& value);

  private:
    struct InFlight
    {
      int x, z;
      bool loadedByUs;
      qint64 since;                                      // ms on _clock when it was requested / found loaded
      bool loadedSeen = false;
    };

    void step();
    void finishScan(bool cancelled);
    bool processTile(InFlight& t, qint64 budgetEnd);
    void releaseTile(InFlight const& t);
    // Tiles loaded only so that the WMOs a tile's WMOs may overlap are there; unloaded once not needed (atEnd: all).
    void releaseExtraTiles(bool atEnd);
    void rebuildList();
    void recheck(std::uint32_t uid);
    void updateTileLabel();
    QTreeWidgetItem* makeItem(MapCheck::Finding const& f, bool ignored);
    World* world() const;
    MapCheck::SupportContext context() const;

    QPointer<MapView> _view;
    MapCheckTilePicker* _picker = nullptr;
    QLabel* _tileLabel = nullptr;
    std::vector<std::pair<std::string, QCheckBox*>> _checkBoxes;
    QCheckBox* _includeM2 = nullptr;
    QCheckBox* _includeWmo = nullptr;
    QDoubleSpinBox* _tolerance = nullptr;
    QDoubleSpinBox* _partial = nullptr;
    QDoubleSpinBox* _buried = nullptr;
    QDoubleSpinBox* _maxTilt = nullptr;
    QDoubleSpinBox* _overlapTol = nullptr;
    QComboBox* _upright = nullptr;
    QLineEdit* _skip = nullptr;
    QPushButton* _runButton = nullptr;
    QPushButton* _cancelButton = nullptr;
    QProgressBar* _progress = nullptr;
    QLabel* _status = nullptr;
    QTreeWidget* _list = nullptr;
    QCheckBox* _showIgnored = nullptr;
    QLabel* _listLabel = nullptr;

    MapCheck::IgnoreList _ignore;
    std::vector<MapCheck::Finding> _findings;

    // scan state
    bool _scanning = false;
    QTimer _timer;
    QElapsedTimer _clock;
    std::vector<std::pair<int, int>> _queue;
    std::vector<InFlight> _inflight;
    int _tilesTotal = 0, _tilesDone = 0, _objectsDone = 0, _notLoaded = 0;
    // the tile being processed: its object uids and how far it got
    int _curX = -1, _curZ = -1;
    std::vector<std::uint32_t> _curUids;
    size_t _curNext = 0;
    std::set<std::pair<std::uint32_t, int>> _seen;     // uid + kind already reported this scan
    // WMO overlap pass of the tile being processed: the pairs it owns (lower uid homed here) and how far it got
    MapCheck::OverlapChecker _overlap;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> _curPairs;
    size_t _curPairNext = 0;
    bool _curPairsBuilt = false;
    std::vector<std::pair<int, int>> _extraTiles;
    std::set<std::pair<std::uint32_t, std::uint32_t>> _seenPairs;
    MapCheck::OverlapChecker::Stats _lastOverlap;
    double _lastSeconds = 0;
    int _lastTiles = 0, _lastObjects = 0;
    bool _lastCancelled = false;
  };
}
