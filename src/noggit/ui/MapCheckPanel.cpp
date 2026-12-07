// This file is part of Noggit3, licensed under GNU General Public License (version 3).

#include <noggit/ui/MapCheckPanel.hpp>

#include <noggit/Action.hpp>
#include <noggit/ActionManager.hpp>
#include <noggit/MapHeaders.h>
#include <noggit/MapTile.h>
#include <noggit/MapView.h>
#include <noggit/Model.h>
#include <noggit/ModelInstance.h>
#include <noggit/SceneObject.hpp>
#include <noggit/TileIndex.hpp>
#include <noggit/WMO.h>
#include <noggit/WMOInstance.h>
#include <noggit/World.h>
#include <noggit/everwood/EverwoodLayer.hpp>
#include <noggit/project/CurrentProject.hpp>
#include <noggit/project/ApplicationProject.h>
#include <opengl/context.hpp>
#include <opengl/context.inl>

#include <QtCore/QFileInfo>
#include <QtCore/QSignalBlocker>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMenu>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace Noggit::Ui
{
  namespace
  {
    QPointer<MapCheckPanel> g_current;

    constexpr int MAX_ROWS = 1500;           // rows with buttons in the list; the rest are counted, not shown
    constexpr int MAX_INFLIGHT = 4;          // tiles loading at once during a scan
    constexpr qint64 MODEL_WAIT_MS = 30000;  // a tile whose models still load after this is scanned anyway
    constexpr int STEP_BUDGET_MS = 30;       // per timer step, so the editor stays responsive

    enum Column { ColKind = 0, ColModel, ColValue, ColActions, ColTile, ColPos, ColCount };

    class FindingItem : public QTreeWidgetItem
    {
    public:
      using QTreeWidgetItem::QTreeWidgetItem;
      bool operator<(QTreeWidgetItem const& other) const override
      {
        int const col = treeWidget() ? treeWidget()->sortColumn() : 0;
        QVariant const a = data(col, Qt::UserRole + 1), b = other.data(col, Qt::UserRole + 1);
        if (a.isValid() && b.isValid())
          return a.toDouble() < b.toDouble();
        return QTreeWidgetItem::operator<(other);
      }
    };

    QString fileName(std::string const& path)
    {
      QString p = QString::fromStdString(path);
      p.replace('\\', '/');
      return p.section('/', -1);
    }

    bool samePair(MapCheck::Finding const& f, std::uint32_t a, std::uint32_t b)
    {
      return f.pair && ((f.uid == a && f.uid2 == b) || (f.uid == b && f.uid2 == a));
    }
  }

  QCheckBox* makeFollowGroundCheckBox(QWidget* parent)
  {
    auto* box = new QCheckBox("Objects follow the ground", parent);
    box->setToolTip("Everwood Map Check: when a terrain edit changes the ground under an object that was resting on it,\n"
                    "the object moves with the ground (same undo step). Floating objects and objects on WMO floors stay.\n"
                    "Off: the stock Snap options apply.");
    box->setChecked(MapCheck::followGroundEnabled());
    QObject::connect(box, &QCheckBox::toggled, [](bool on) { MapCheck::setFollowGroundEnabled(on); });
    MapCheck::addFollowGroundListener(box, [box](bool on)
    {
      QSignalBlocker const blocker(box);
      box->setChecked(on);
    });
    QObject::connect(box, &QObject::destroyed, [box] { MapCheck::removeFollowGroundListener(box); });
    return box;
  }

  // ------------------------------------------------------------------------------------------- tile picker
  MapCheckTilePicker::MapCheckTilePicker(QWidget* parent)
    : QWidget(parent)
  {
    setMouseTracking(false);
    setToolTip("ADT tiles: grey = exists, green = loaded, gold = selected, white frame = camera.\n"
               "Click or drag to select; the first cell decides select or unselect.");
  }

  void MapCheckTilePicker::setView(MapView* view)
  {
    _view = view;
    update();
  }

  float MapCheckTilePicker::cell() const
  {
    return std::max(3.f, float(std::min(width(), height()) - 2) / 64.f);
  }

  QSize MapCheckTilePicker::sizeHint() const
  {
    return QSize(64 * 3 + 2, 64 * 3 + 2);
  }

  QSize MapCheckTilePicker::minimumSizeHint() const
  {
    return QSize(64 * 3 + 2, 64 * 3 + 2);
  }

  bool MapCheckTilePicker::exists(int x, int z) const
  {
    World* world = _view ? _view->getWorld() : nullptr;
    return world && world->mapIndex.hasTile(TileIndex(std::size_t(x), std::size_t(z)));
  }

  void MapCheckTilePicker::setSelected(int x, int z, bool on)
  {
    if (x < 0 || z < 0 || x >= 64 || z >= 64)
      return;
    if (on && !exists(x, z))
      return;
    _sel[size_t(z * 64 + x)] = on;
    update();
    emit selectionChanged();
  }

  void MapCheckTilePicker::clearSelection()
  {
    _sel.fill(false);
    update();
    emit selectionChanged();
  }

  int MapCheckTilePicker::count() const
  {
    return int(std::count(_sel.begin(), _sel.end(), true));
  }

  std::vector<std::pair<int, int>> MapCheckTilePicker::selection() const
  {
    std::vector<std::pair<int, int>> out;
    for (int z = 0; z < 64; ++z)
      for (int x = 0; x < 64; ++x)
        if (_sel[size_t(z * 64 + x)])
          out.emplace_back(x, z);
    return out;
  }

  bool MapCheckTilePicker::cellAt(QPoint p, int& x, int& z) const
  {
    float const c = cell();
    x = int(std::floor(float(p.x() - 1) / c));
    z = int(std::floor(float(p.y() - 1) / c));
    return x >= 0 && z >= 0 && x < 64 && z < 64;
  }

  void MapCheckTilePicker::paintEvent(QPaintEvent*)
  {
    QPainter painter(this);
    float const c = cell();
    painter.fillRect(rect(), QColor(24, 24, 26));
    World* world = _view ? _view->getWorld() : nullptr;
    int camX = -1, camZ = -1;
    if (_view)
    {
      TileIndex const cam(_view->getCamera()->position);
      camX = int(cam.x);
      camZ = int(cam.z);
    }
    for (int z = 0; z < 64; ++z)
      for (int x = 0; x < 64; ++x)
      {
        TileIndex const t{ std::size_t(x), std::size_t(z) };
        bool const has = world && world->mapIndex.hasTile(t);
        if (!has)
          continue;
        bool const loaded = world->mapIndex.tileLoaded(t);
        bool const sel = _sel[size_t(z * 64 + x)];
        QColor color = loaded ? QColor(84, 120, 84) : QColor(78, 78, 82);
        if (sel)
          color = loaded ? QColor(240, 196, 80) : QColor(200, 150, 50);
        painter.fillRect(QRectF(1.f + float(x) * c, 1.f + float(z) * c, c - (c > 4.f ? 1.f : 0.f), c - (c > 4.f ? 1.f : 0.f)), color);
      }
    if (camX >= 0 && camZ >= 0 && camX < 64 && camZ < 64)
    {
      painter.setPen(QPen(Qt::white, 1.5));
      painter.drawRect(QRectF(1.f + float(camX) * c - 1.f, 1.f + float(camZ) * c - 1.f, c + 1.f, c + 1.f));
    }
  }

  void MapCheckTilePicker::mousePressEvent(QMouseEvent* e)
  {
    int x, z;
    if (!cellAt(e->pos(), x, z) || !exists(x, z))
      return;
    _dragging = true;
    _dragValue = !selected(x, z);
    setSelected(x, z, _dragValue);
  }

  void MapCheckTilePicker::mouseMoveEvent(QMouseEvent* e)
  {
    int x, z;
    if (_dragging && cellAt(e->pos(), x, z) && exists(x, z) && selected(x, z) != _dragValue)
      setSelected(x, z, _dragValue);
  }

  void MapCheckTilePicker::mouseReleaseEvent(QMouseEvent*)
  {
    _dragging = false;
  }

  // ------------------------------------------------------------------------------------------------ panel
  MapCheckPanel* MapCheckPanel::current()
  {
    return g_current.data();
  }

  MapCheckPanel::MapCheckPanel(MapView* view, QWidget* parent)
    : QWidget(parent)
    , _view(view)
  {
    g_current = this;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);

    // tiles
    auto* tiles = new QGroupBox("Tiles to check", this);
    auto* tilesLayout = new QVBoxLayout(tiles);
    _picker = new MapCheckTilePicker(tiles);
    _picker->setView(view);
    tilesLayout->addWidget(_picker, 0, Qt::AlignHCenter);
    auto* tileButtons = new QHBoxLayout();
    for (auto const& [label, mode] : { std::pair<char const*, char const*>{ "Current tile", "current" }, { "Loaded tiles", "loaded" }
                                     , { "All tiles", "all" }, { "Clear", "clear" } })
    {
      auto* b = new QPushButton(label, tiles);
      QString const m = mode;
      connect(b, &QPushButton::clicked, this, [this, m] { selectTiles(m); });
      tileButtons->addWidget(b);
    }
    tilesLayout->addLayout(tileButtons);
    _tileLabel = new QLabel(tiles);
    tilesLayout->addWidget(_tileLabel);
    connect(_picker, &MapCheckTilePicker::selectionChanged, this, [this] { updateTileLabel(); });
    layout->addWidget(tiles);

    // checks
    auto* checks = new QGroupBox("Checks", this);
    auto* form = new QFormLayout(checks);
    for (auto const& type : MapCheck::checkTypes())
    {
      auto* box = new QCheckBox(QString::fromStdString(type.label), checks);
      box->setChecked(type.defaultOn);
      form->addRow(box);
      _checkBoxes.emplace_back(type.id, box);
    }
    auto* include = new QHBoxLayout();
    _includeM2 = new QCheckBox("M2 doodads", checks);
    _includeM2->setChecked(true);
    _includeWmo = new QCheckBox("WMOs", checks);
    _includeWmo->setChecked(true);
    include->addWidget(_includeM2);
    include->addWidget(_includeWmo);
    include->addStretch(1);
    form->addRow("Objects:", include);
    auto spin = [&](double lo, double hi, double v, double step, QString suffix, int decimals = 2)
    {
      auto* s = new QDoubleSpinBox(checks);
      s->setRange(lo, hi);
      s->setDecimals(decimals);
      s->setSingleStep(step);
      s->setValue(v);
      s->setSuffix(suffix);
      return s;
    };
    _tolerance = spin(0.05, 5.0, 0.3, 0.05, " yd");
    _tolerance->setToolTip("A base point within this of the ground / floor touches it. Floating = no base point touches.");
    form->addRow("Hover threshold:", _tolerance);
    _partial = spin(5, 95, 20, 5, " %", 0);
    _partial->setToolTip("Partly floating: at least this share of the base hangs more than the threshold over the ground.");
    form->addRow("Partly: hanging share:", _partial);
    _buried = spin(0.5, 50, 2.0, 0.5, " yd", 1);
    _buried->setToolTip("Buried: sunk deeper than this at every base point.");
    form->addRow("Buried deeper than:", _buried);
    _overlapTol = spin(0.0, 5.0, 0.2, 0.05, " yd");
    _overlapTol->setToolTip("WMO overlap: two WMOs that cut into each other by no more than this only touch (not reported).\n"
                            "The value of a row is how deep the deepest point of one WMO is inside the other.");
    form->addRow("Overlap: touching within:", _overlapTol);
    _maxTilt = spin(0, 60, 30, 5, " deg", 0);
    _maxTilt->setToolTip("Align to terrain: steeper ground clamps to this tilt.");
    form->addRow("Align: max tilt:", _maxTilt);
    _upright = new QComboBox(checks);
    _upright->addItems({ "Plants upright (by model name)", "Always keep upright", "Never keep upright" });
    _upright->setToolTip("Align to terrain: trees, bushes, plants, flowers, grass, mushrooms, lamps and torches stay upright\n"
                         "by default (model path contains tree / bush / plant / shrub / flower / fern / grass / palm / vine /\n"
                         "reed / cactus / mushroom / lamp / torch); rocks, crates, fences and buildings tilt.");
    form->addRow("Align: upright:", _upright);
    _skip = new QLineEdit(QString::fromStdString(MapCheck::Settings::defaultSkipPatterns()), checks);
    _skip->setToolTip("Never report models whose path contains one of these words (';'-separated): things that hang\n"
                      "or fly on purpose - birds and critters, banners, lanterns, chains, wall torches, effects.");
    form->addRow("Skip models with:", _skip);
    connect(_skip, &QLineEdit::editingFinished, this, [this] { readSettings(); });
    form->addRow(makeFollowGroundCheckBox(checks));
    auto* selRow = new QHBoxLayout();
    auto* restSel = new QPushButton("Rest selection", checks);
    restSel->setToolTip("Drop (or lift) the selected objects until their base touches the ground. Shift+Page Down.");
    connect(restSel, &QPushButton::clicked, this, [this] { restSelection(); });
    auto* alignSel = new QPushButton("Align selection", checks);
    alignSel->setToolTip("Tilt the selected objects to the ground under them, then rest them. Ctrl+Page Down.");
    connect(alignSel, &QPushButton::clicked, this, [this] { alignSelection(); });
    selRow->addWidget(restSel);
    selRow->addWidget(alignSel);
    form->addRow(selRow);
    layout->addWidget(checks);

    for (QDoubleSpinBox* s : { _tolerance, _partial, _buried, _maxTilt, _overlapTol })
      connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] { readSettings(); });
    connect(_upright, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { readSettings(); });

    // run
    auto* runRow = new QHBoxLayout();
    _runButton = new QPushButton("Run check", this);
    _cancelButton = new QPushButton("Cancel", this);
    _cancelButton->setEnabled(false);
    connect(_runButton, &QPushButton::clicked, this, [this] { runScan(); });
    connect(_cancelButton, &QPushButton::clicked, this, [this] { cancelScan(); });
    runRow->addWidget(_runButton);
    runRow->addWidget(_cancelButton);
    _progress = new QProgressBar(this);
    _progress->setRange(0, 1);
    _progress->setValue(0);
    runRow->addWidget(_progress, 1);
    layout->addLayout(runRow);
    _status = new QLabel("Pick tiles, then Run check.", this);
    _status->setWordWrap(true);
    layout->addWidget(_status);

    // results
    _list = new QTreeWidget(this);
    _list->setColumnCount(ColCount);
    _list->setHeaderLabels({ "Kind", "Object", "Value", "", "Tile", "Position (WoW x, y, z)" });
    _list->setRootIsDecorated(false);
    _list->setAlternatingRowColors(false);   // the dark theme draws light alternate rows under light text
    _list->setUniformRowHeights(true);
    _list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    _list->setSortingEnabled(true);
    _list->sortByColumn(ColValue, Qt::DescendingOrder);
    _list->header()->setSectionResizeMode(ColModel, QHeaderView::Interactive);
    _list->setColumnWidth(ColModel, 260);
    _list->setMinimumHeight(320);
    _list->header()->setStretchLastSection(false);
    connect(_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int)
    {
      if (item->data(ColKind, Qt::UserRole + 3).toBool())
        jumpToPair(item->data(ColKind, Qt::UserRole).toUInt(), item->data(ColKind, Qt::UserRole + 2).toUInt());
      else
        jumpTo(item->data(ColKind, Qt::UserRole).toUInt());
    });
    layout->addWidget(_list, 1);

    auto* bulk = new QHBoxLayout();
    auto* fixAll = new QPushButton("Fix all shown", this);
    connect(fixAll, &QPushButton::clicked, this, [this] { fixAllShown(); });
    auto* selAll = new QPushButton("Select all shown", this);
    connect(selAll, &QPushButton::clicked, this, [this] { selectAllShown(); });
    _showIgnored = new QCheckBox("Show ignored", this);
    connect(_showIgnored, &QCheckBox::toggled, this, [this](bool on) { setShowIgnored(on); });
    auto* unignore = new QPushButton("Un-ignore", this);
    unignore->setToolTip("Un-ignore the selected rows (tick Show ignored to see them).");
    connect(unignore, &QPushButton::clicked, this, [this]
    {
      std::vector<std::pair<std::uint32_t, std::uint32_t>> rows;   // (uid, uid2 or 0 for single findings)
      for (auto* item : _list->selectedItems())
        rows.emplace_back(item->data(ColKind, Qt::UserRole).toUInt()
                          , item->data(ColKind, Qt::UserRole + 3).toBool() ? item->data(ColKind, Qt::UserRole + 2).toUInt() : 0u);
      for (auto const& [a, b] : rows)
      {
        if (b)
          ignorePair(a, b, false);
        else
          ignoreUid(a, false);
      }
    });
    bulk->addWidget(fixAll);
    bulk->addWidget(selAll);
    bulk->addWidget(_showIgnored);
    bulk->addWidget(unignore);
    bulk->addStretch(1);
    layout->addLayout(bulk);
    _listLabel = new QLabel(this);
    layout->addWidget(_listLabel);

    connect(&_timer, &QTimer::timeout, this, [this] { step(); });

    reloadIgnoreList();
    readSettings();
    updateTileLabel();
    rebuildList();
  }

  MapCheckPanel::~MapCheckPanel()
  {
    _timer.stop();
  }

  World* MapCheckPanel::world() const
  {
    return _view ? _view->getWorld() : nullptr;
  }

  MapCheck::SupportContext MapCheckPanel::context() const
  {
    return MapCheck::SupportContext(world(), MapCheck::activeLayer(world()));
  }

  void MapCheckPanel::readSettings()
  {
    auto& s = MapCheck::globalSettings();
    for (auto const& [id, box] : _checkBoxes)
    {
      if (id == "floating") s.checkFloating = box->isChecked();
      else if (id == "partly_floating") s.checkPartly = box->isChecked();
      else if (id == "buried") s.checkBuried = box->isChecked();
      else if (id == "wmo_overlap") s.checkOverlap = box->isChecked();
      else if (id == "duplicate_wmo") s.checkDuplicate = box->isChecked();
    }
    s.overlapTolerance = float(_overlapTol->value());
    s.includeM2 = _includeM2->isChecked();
    s.includeWmo = _includeWmo->isChecked();
    s.tolerance = float(_tolerance->value());
    s.partialFraction = float(_partial->value() / 100.0);
    s.buriedDepth = float(_buried->value());
    s.maxTiltDeg = float(_maxTilt->value());
    s.uprightMode = _upright->currentIndex();
    s.skipPatterns = _skip->text().toStdString();
  }

  bool MapCheckPanel::setOption(QString const& key, QString const& value)
  {
    bool ok = true;
    if (key == "tolerance") _tolerance->setValue(value.toDouble());
    else if (key == "partial") _partial->setValue(value.toDouble());
    else if (key == "buried_depth") _buried->setValue(value.toDouble());
    else if (key == "maxtilt") _maxTilt->setValue(value.toDouble());
    else if (key == "overlap_tolerance") _overlapTol->setValue(value.toDouble());
    else if (key == "upright") _upright->setCurrentIndex(value.toInt());
    else if (key == "skip") _skip->setText(value == "-" ? QString() : QString(value).replace('|', ' '));
    else if (key == "m2") _includeM2->setChecked(value.toInt() != 0);
    else if (key == "wmo") _includeWmo->setChecked(value.toInt() != 0);
    else
    {
      ok = false;
      for (auto const& [id, box] : _checkBoxes)
        if (key.toStdString() == id)
        {
          box->setChecked(value.toInt() != 0);
          ok = true;
        }
    }
    readSettings();
    return ok;
  }

  void MapCheckPanel::reloadIgnoreList()
  {
    if (auto* project = Noggit::Project::CurrentProject::get())
      _ignore.load(project->ProjectPath);
  }

  void MapCheckPanel::updateTileLabel()
  {
    _tileLabel->setText(QString("%1 tile(s) selected").arg(_picker->count()));
  }

  void MapCheckPanel::selectTiles(QString const& mode)
  {
    World* w = world();
    if (!w)
      return;
    QSignalBlocker const blocker(_picker);
    if (mode == "clear" || mode == "current" || mode == "loaded" || mode == "all")
      _picker->clearSelection();
    if (mode == "current")
    {
      TileIndex const t(_view->getCamera()->position);
      _picker->setSelected(int(t.x), int(t.z), true);
    }
    else if (mode == "loaded")
    {
      for (MapTile* tile : w->mapIndex.loaded_tiles())
        _picker->setSelected(int(tile->index.x), int(tile->index.z), true);
    }
    else if (mode == "all")
    {
      for (int z = 0; z < 64; ++z)
        for (int x = 0; x < 64; ++x)
          if (w->mapIndex.hasTile(TileIndex(std::size_t(x), std::size_t(z))))
            _picker->setSelected(x, z, true);
    }
    updateTileLabel();
  }

  void MapCheckPanel::setTileSelected(int x, int z, bool on)
  {
    _picker->setSelected(x, z, on);
    updateTileLabel();
  }

  int MapCheckPanel::selectedTileCount() const
  {
    return _picker->count();
  }

  bool MapCheckPanel::isIgnored(MapCheck::Finding const& f) const
  {
    World* w = world();
    return w && _ignore.contains(int(w->getMapID()), f);
  }

  // ------------------------------------------------------------------------------------------------- scan
  void MapCheckPanel::runScan()
  {
    if (_scanning || !world())
      return;
    readSettings();
    _queue = _picker->selection();
    // nearest the camera first
    TileIndex const cam(_view->getCamera()->position);
    std::sort(_queue.begin(), _queue.end(), [&](auto const& a, auto const& b)
    {
      auto d = [&](std::pair<int, int> const& t) { return std::abs(t.first - int(cam.x)) + std::abs(t.second - int(cam.z)); };
      return d(a) > d(b);   // popped from the back
    });
    _findings.clear();
    _seen.clear();
    _seenPairs.clear();
    _overlap.clear();
    _curPairs.clear();
    _curPairNext = 0;
    _curPairsBuilt = false;
    _inflight.clear();
    _curX = _curZ = -1;
    _curUids.clear();
    _curNext = 0;
    _tilesTotal = int(_queue.size());
    _tilesDone = _objectsDone = _notLoaded = 0;
    _scanning = true;
    _lastCancelled = false;
    _clock.start();
    _progress->setRange(0, std::max(1, _tilesTotal));
    _progress->setValue(0);
    _runButton->setEnabled(false);
    _cancelButton->setEnabled(true);
    _status->setText(QString("Checking %1 tile(s)...").arg(_tilesTotal));
    rebuildList();
    _timer.start(1);
  }

  void MapCheckPanel::cancelScan()
  {
    if (_scanning)
      finishScan(true);
  }

  void MapCheckPanel::releaseTile(InFlight const& t)
  {
    World* w = world();
    if (!w || !t.loadedByUs)
      return;
    TileIndex const ti(std::size_t(t.x), std::size_t(t.z));
    MapTile* tile = w->mapIndex.getTile(ti);
    // What Noggit itself does after a whole-map pass: unload what it loaded, unless the tile has unsaved changes.
    if (tile && w->mapIndex.tileLoaded(ti) && !tile->changed.load())
    {
      _view->makeCurrent();
      OpenGL::context::scoped_setter const _(::gl, _view->context());
      w->mapIndex.unloadTile(ti);
    }
  }

  void MapCheckPanel::releaseExtraTiles(bool atEnd)
  {
    std::vector<std::pair<int, int>> keep;
    for (auto const& [x, z] : _extraTiles)
    {
      auto const same = [x = x, z = z](auto const& t) { return t.first == x && t.second == z; };
      bool const pending = std::any_of(_inflight.begin(), _inflight.end(), [x = x, z = z](InFlight const& t) { return t.x == x && t.z == z; })
                        || std::any_of(_queue.begin(), _queue.end(), same);
      if (pending && !atEnd)
      {
        keep.emplace_back(x, z);   // checked later in this scan: released with the scan
        continue;
      }
      releaseTile(InFlight{ x, z, true, 0, false });
    }
    _extraTiles = std::move(keep);
  }

  void MapCheckPanel::finishScan(bool cancelled)
  {
    _timer.stop();
    for (auto const& t : _inflight)
      releaseTile(t);
    _inflight.clear();
    _queue.clear();
    releaseExtraTiles(true);
    _scanning = false;
    _lastCancelled = cancelled;
    _lastSeconds = double(_clock.elapsed()) / 1000.0;
    _lastTiles = _tilesDone;
    _lastObjects = _objectsDone;
    _lastOverlap = _overlap.stats;
    _overlap.clear();                // the transformed triangles are only kept during a scan
    _curPairs.clear();
    _runButton->setEnabled(true);
    _cancelButton->setEnabled(false);
    _progress->setValue(_tilesDone);
    _status->setText(summary());
    rebuildList();
    _picker->update();
  }

  QString MapCheckPanel::summary() const
  {
    QString s = QString("%1 %2 of %3 tile(s), %4 object(s) in %5 s: %6 finding(s)")
      .arg(_lastCancelled ? "Cancelled after" : "Checked").arg(_lastTiles).arg(_tilesTotal).arg(_lastObjects)
      .arg(_lastSeconds, 0, 'f', 1).arg(_findings.size());
    if (_notLoaded)
      s += QString(", %1 object(s) not loaded (skipped)").arg(_notLoaded);
    if (_lastOverlap.pairs || _lastOverlap.meshes)
      s += QString("; WMO overlap: %1 pair(s) tested, %2 WMO(s) / %3 triangles transformed in %4 s, tests %5 s (%6 points, %7 rays)")
        .arg(_lastOverlap.pairs).arg(_lastOverlap.meshes).arg(_lastOverlap.triangles).arg(_lastOverlap.meshMs / 1000.0, 0, 'f', 2)
        .arg(_lastOverlap.testMs / 1000.0, 0, 'f', 2).arg(_lastOverlap.samples).arg(_lastOverlap.rays);
    return s;
  }

  bool MapCheckPanel::processTile(InFlight& t, qint64 budgetEnd)
  {
    World* w = world();
    TileIndex const ti(std::size_t(t.x), std::size_t(t.z));
    MapTile* tile = w->mapIndex.getTile(ti);
    if (!tile)
      return true;

    if (_curX != t.x || _curZ != t.z)
    {
      // Wait for the tile's models (a scan of half-loaded objects would miss them), up to MODEL_WAIT_MS.
      std::set<std::uint32_t> uids(tile->get_uids()->begin(), tile->get_uids()->end());
      std::vector<std::uint32_t> mine;
      bool pending = false;
      for (std::uint32_t uid : uids)
      {
        SceneObject* obj = w->getObjectInstance(uid);
        if (!obj || obj->chunk_mover_preview)
          continue;
        TileIndex const home(obj->pos);
        if (int(home.x) != t.x || int(home.z) != t.z)
          continue;   // an object spanning tiles is checked once, on the tile that holds its position
        if (!obj->finishedLoading())
          pending = true;
        mine.push_back(uid);
      }
      if (pending && _clock.elapsed() - t.since < MODEL_WAIT_MS)
        return false;
      _curX = t.x;
      _curZ = t.z;
      _curUids = std::move(mine);
      _curNext = 0;
      _curPairs.clear();
      _curPairNext = 0;
      _curPairsBuilt = false;
    }

    auto ctx = context();
    glm::vec2 const lo(float(t.x) * TILESIZE - 64.f, float(t.z) * TILESIZE - 64.f);
    ctx.gather(lo, lo + glm::vec2(TILESIZE + 128.f));
    auto const& settings = MapCheck::globalSettings();
    while (_curNext < _curUids.size())
    {
      std::uint32_t const uid = _curUids[_curNext++];
      SceneObject* obj = w->getObjectInstance(uid);
      if (!obj)
        continue;
      if (!obj->finishedLoading())
      {
        ++_notLoaded;
        continue;
      }
      ++_objectsDone;
      for (auto& f : MapCheck::checkObject(ctx, obj, settings))
        if (_seen.insert({ f.uid, int(f.kind) }).second)
          _findings.push_back(std::move(f));
      if (_clock.elapsed() >= budgetEnd)
        return false;
    }

    // WMO overlap / duplicate WMO: once the tile's objects are done, the WMO pairs this tile owns. A pair belongs to
    // the tile that holds the position of its lower-uid WMO, so a pair across a tile border is tested once.
    if (settings.checkOverlap || settings.checkDuplicate)
    {
      if (!_curPairsBuilt)
      {
        // A WMO that overlaps one of this tile's WMOs is referenced by a tile under that WMO's box, so those tiles
        // must be loaded (and their WMOs finished) first, or the result would depend on what happens to be loaded.
        if (_clock.elapsed() - t.since < MODEL_WAIT_MS)
        {
          bool waiting = false;
          float const margin = settings.overlapTolerance + 1.f;
          std::vector<std::array<glm::vec3, 2>> boxes;
          for (std::uint32_t uid : _curUids)
          {
            SceneObject* obj = w->getObjectInstance(uid);
            if (!obj || obj->which() != eWMO || !obj->finishedLoading())
              continue;
            auto const e = obj->getExtents();
            boxes.push_back(e);
            TileIndex const lo(glm::vec3(e[0].x - margin, 0.f, e[0].z - margin));
            TileIndex const hi(glm::vec3(e[1].x + margin, 0.f, e[1].z + margin));
            for (std::size_t z = lo.z; z <= hi.z; ++z)
              for (std::size_t x = lo.x; x <= hi.x; ++x)
              {
                TileIndex const n(x, z);
                if (!n.is_valid() || !w->mapIndex.hasTile(n) || w->mapIndex.tileLoaded(n))
                  continue;
                waiting = true;
                if (!w->mapIndex.tileAwaitingLoading(n))
                {
                  w->mapIndex.loadTile(n);
                  _extraTiles.emplace_back(int(x), int(z));
                }
              }
          }
          if (!waiting && !boxes.empty())
            w->getModelInstanceStorage().for_each_wmo_instance([&](WMOInstance& other)
            {
              if (waiting || other.finishedLoading() || other.chunk_mover_preview)
                return;
              auto const& e = other.getExtents();
              for (auto const& b : boxes)
                if (e[0].x <= b[1].x + margin && b[0].x <= e[1].x + margin && e[0].z <= b[1].z + margin && b[0].z <= e[1].z + margin)
                  waiting = true;
            });
          if (waiting)
            return false;
        }
        _curPairsBuilt = true;
        _curPairs.clear();
        _curPairNext = 0;
        for (std::uint32_t uid : _curUids)
        {
          SceneObject* obj = w->getObjectInstance(uid);
          if (!obj || obj->which() != eWMO)
            continue;
          for (WMOInstance* b : MapCheck::OverlapChecker::partners(w, static_cast<WMOInstance*>(obj), settings))
            _curPairs.emplace_back(uid, b->uid);
        }
      }
      while (_curPairNext < _curPairs.size())
      {
        auto const [ua, ub] = _curPairs[_curPairNext++];
        SceneObject* oa = w->getObjectInstance(ua);
        SceneObject* ob = w->getObjectInstance(ub);
        if (oa && ob && oa->which() == eWMO && ob->which() == eWMO && _seenPairs.insert({ ua, ub }).second)
          if (auto fd = _overlap.checkPair(static_cast<WMOInstance*>(oa), static_cast<WMOInstance*>(ob), settings))
            _findings.push_back(std::move(*fd));
        if (_clock.elapsed() >= budgetEnd)
          return false;
      }
    }
    _curX = _curZ = -1;
    _curUids.clear();
    _curPairs.clear();
    _curPairNext = 0;
    _curPairsBuilt = false;
    return true;
  }

  void MapCheckPanel::step()
  {
    World* w = world();
    if (!_scanning)
      return;
    if (!w)
    {
      finishScan(true);
      return;
    }
    qint64 const budgetEnd = _clock.elapsed() + STEP_BUDGET_MS;

    // keep a few tiles loading
    while (int(_inflight.size()) < MAX_INFLIGHT && !_queue.empty())
    {
      auto const [x, z] = _queue.back();
      _queue.pop_back();
      TileIndex const ti{ std::size_t(x), std::size_t(z) };
      if (!w->mapIndex.hasTile(ti))
      {
        ++_tilesDone;
        continue;
      }
      bool const was = w->mapIndex.tileLoaded(ti) || w->mapIndex.tileAwaitingLoading(ti);
      if (!was)
        w->mapIndex.loadTile(ti);
      _inflight.push_back({ x, z, !was, _clock.elapsed(), false });
    }

    // the tile in progress first, then any loaded one
    std::sort(_inflight.begin(), _inflight.end(), [&](InFlight const& a, InFlight const& b)
    {
      bool const ac = a.x == _curX && a.z == _curZ, bc = b.x == _curX && b.z == _curZ;
      return ac > bc;
    });
    for (size_t i = 0; i < _inflight.size() && _clock.elapsed() < budgetEnd;)
    {
      InFlight& t = _inflight[i];
      TileIndex const ti(std::size_t(t.x), std::size_t(t.z));
      if (!w->mapIndex.tileLoaded(ti))
      {
        // Noggit's own unloader may take a far tile back before it was checked: ask again.
        if (!w->mapIndex.tileAwaitingLoading(ti))
        {
          w->mapIndex.loadTile(ti);
          t.loadedByUs = true;
        }
        ++i;
        continue;
      }
      if (!t.loadedSeen)
      {
        t.loadedSeen = true;
        t.since = _clock.elapsed();
      }
      if (!processTile(t, budgetEnd))
      {
        if (_curX == t.x && _curZ == t.z)
          break;   // budget spent in the middle of this tile
        ++i;       // models still loading: try another tile
        continue;
      }
      releaseTile(t);
      _inflight.erase(_inflight.begin() + long(i));
      ++_tilesDone;
      releaseExtraTiles(false);
    }

    _progress->setValue(_tilesDone);
    _status->setText(QString("Checking... %1 / %2 tile(s), %3 object(s), %4 finding(s)")
                       .arg(_tilesDone).arg(_tilesTotal).arg(_objectsDone).arg(_findings.size()));
    if (_queue.empty() && _inflight.empty())
      finishScan(false);
  }

  // ---------------------------------------------------------------------------------------------- results
  QTreeWidgetItem* MapCheckPanel::makeItem(MapCheck::Finding const& f, bool ignored)
  {
    auto* item = new FindingItem();
    glm::vec3 const wow = Everwood::noggitToWow(f.pos);
    item->setText(ColKind, MapCheck::kindLabel(f.kind));
    item->setSizeHint(ColKind, QSize(0, 26));
    item->setData(ColKind, Qt::UserRole, f.uid);
    item->setData(ColKind, Qt::UserRole + 2, f.uid2);
    item->setData(ColKind, Qt::UserRole + 3, f.pair);
    if (f.pair)
    {
      item->setText(ColModel, fileName(f.model) + QString(" (%1) x ").arg(f.uid) + fileName(f.model2) + QString(" (%1)").arg(f.uid2));
      item->setToolTip(ColModel, QString::fromStdString(f.model + "\n" + f.model2 + "\n" + f.detail));
    }
    else
    {
      item->setText(ColModel, fileName(f.model) + QString(" (%1)").arg(f.uid));
      item->setToolTip(ColModel, QString::fromStdString(f.model + "\n" + f.detail));
    }
    item->setText(ColTile, QString("%1_%2").arg(f.tileX).arg(f.tileZ));
    item->setData(ColTile, Qt::UserRole + 1, f.tileX * 64 + f.tileZ);
    item->setText(ColPos, QString("%1, %2, %3").arg(wow.x, 0, 'f', 1).arg(wow.y, 0, 'f', 1).arg(wow.z, 0, 'f', 1));
    if (f.kind == MapCheck::Kind::DuplicateWmo)
      item->setText(ColValue, "duplicate");
    else if (f.kind == MapCheck::Kind::PartlyFloating)
      item->setText(ColValue, QString("%1% hangs, %2 yd").arg(int(std::lround(f.fraction * 100.f))).arg(f.value, 0, 'f', 2));
    else if (f.value >= 999.f)
      item->setText(ColValue, "no ground");
    else
      item->setText(ColValue, QString("%1 yd").arg(f.value, 0, 'f', 2));
    item->setData(ColValue, Qt::UserRole + 1, double(f.value));
    item->setToolTip(ColValue, QString::fromStdString(f.detail));
    if (ignored)
      for (int c = 0; c < ColCount; ++c)
        item->setForeground(c, QColor(130, 130, 130));
    return item;
  }

  int MapCheckPanel::shownCount() const
  {
    int n = 0;
    for (auto const& f : _findings)
      if (_showIgnored->isChecked() || !isIgnored(f))
        ++n;
    return n;
  }

  void MapCheckPanel::rebuildList()
  {
    _list->setSortingEnabled(false);
    _list->clear();
    int shown = 0, hidden = 0, ignored = 0;
    for (auto const& f : _findings)
    {
      bool const ign = isIgnored(f);
      if (ign)
        ++ignored;
      if (ign && !_showIgnored->isChecked())
        continue;
      if (shown >= MAX_ROWS)
      {
        ++hidden;
        continue;
      }
      ++shown;
      QTreeWidgetItem* item = makeItem(f, ign);
      _list->addTopLevelItem(item);

      std::uint32_t const uid = f.uid;
      auto* actions = new QWidget(_list);
      auto* row = new QHBoxLayout(actions);
      row->setContentsMargins(0, 0, 0, 0);
      row->setSpacing(2);
      // the theme's button padding clips the text in a list row
      actions->setStyleSheet("QPushButton, QToolButton { padding: 0px 4px; margin: 0px; }");
      if (f.pair)
      {
        // a pair has no auto-fix (some overlaps are on purpose): Jump, Select both, Ignore (keyed by the pair)
        std::uint32_t const uid2 = f.uid2;
        auto* jump = new QPushButton("Jump", actions);
        jump->setToolTip("Camera to the deepest intersection point, both WMOs selected");
        connect(jump, &QPushButton::clicked, this, [this, uid, uid2] { jumpToPair(uid, uid2); });
        auto* both = new QPushButton("Select both", actions);
        both->setToolTip("No auto-fix: some overlaps are on purpose. Select both WMOs and move one by hand.");
        connect(both, &QPushButton::clicked, this, [this, uid, uid2] { selectPair(uid, uid2); });
        bool const nowIgnored = isIgnored(f);
        auto* ignButton = new QPushButton(nowIgnored ? "Un-ignore" : "Ignore", actions);
        ignButton->setToolTip("Ignore this pair (both uids and models, in either order)");
        connect(ignButton, &QPushButton::clicked, this, [this, uid, uid2, nowIgnored] { ignorePair(uid, uid2, !nowIgnored); });
        for (QWidget* b : { static_cast<QWidget*>(jump), static_cast<QWidget*>(both), static_cast<QWidget*>(ignButton) })
          b->setFixedHeight(22);
        jump->setMinimumWidth(48);
        both->setMinimumWidth(78);
        ignButton->setMinimumWidth(70);
        row->addWidget(jump);
        row->addWidget(both);
        row->addWidget(ignButton);
        _list->setItemWidget(item, ColActions, actions);
        continue;
      }
      auto* jump = new QPushButton("Jump", actions);
      jump->setToolTip("Camera to the object and select it");
      connect(jump, &QPushButton::clicked, this, [this, uid] { jumpTo(uid); });
      auto* fix = new QToolButton(actions);
      {
        MapCheck::FixKind const def = f.fixes.empty() ? MapCheck::FixKind::Rest : f.fixes.front();
        fix->setText(def == MapCheck::FixKind::Settle ? "Fix: Settle" : def == MapCheck::FixKind::Align ? "Fix: Align" : "Fix: Rest");
      }
      fix->setToolButtonStyle(Qt::ToolButtonTextOnly);
      fix->setMinimumWidth(78);
      fix->setToolTip(QString("Fix: %1 (arrow: other fixes)").arg(MapCheck::fixLabel(f.fixes.empty() ? MapCheck::FixKind::Rest : f.fixes.front())));
      fix->setPopupMode(QToolButton::MenuButtonPopup);
      auto* menu = new QMenu(fix);
      for (MapCheck::FixKind fk : { MapCheck::FixKind::Rest, MapCheck::FixKind::Settle, MapCheck::FixKind::Align })
      {
        QAction* a = menu->addAction(MapCheck::fixLabel(fk));
        connect(a, &QAction::triggered, this, [this, uid, fk] { fixUid(uid, int(fk)); });
      }
      QAction* upright = menu->addAction("Align, keep upright");
      connect(upright, &QAction::triggered, this, [this, uid]
      {
        if (SceneObject* obj = world() ? world()->getObjectInstance(uid) : nullptr)
        {
          if (NOGGIT_CUR_ACTION)
            NOGGIT_ACTION_MGR->endAction();
          NOGGIT_ACTION_MGR->beginAction(_view, Noggit::ActionFlags::eOBJECTS_TRANSFORMED);
          auto ctx = context();
          MapCheck::alignObject(ctx, obj, MapCheck::globalSettings(), 1);
          NOGGIT_ACTION_MGR->endAction();
          recheck(uid);
          rebuildList();
        }
      });
      QAction* tilt = menu->addAction("Align, tilt (even plants)");
      connect(tilt, &QAction::triggered, this, [this, uid]
      {
        if (SceneObject* obj = world() ? world()->getObjectInstance(uid) : nullptr)
        {
          if (NOGGIT_CUR_ACTION)
            NOGGIT_ACTION_MGR->endAction();
          NOGGIT_ACTION_MGR->beginAction(_view, Noggit::ActionFlags::eOBJECTS_TRANSFORMED);
          auto ctx = context();
          MapCheck::alignObject(ctx, obj, MapCheck::globalSettings(), 0);
          NOGGIT_ACTION_MGR->endAction();
          recheck(uid);
          rebuildList();
        }
      });
      fix->setMenu(menu);
      connect(fix, &QToolButton::clicked, this, [this, uid] { fixUid(uid, -1); });
      auto* ignButton = new QPushButton(isIgnored(f) ? "Un-ignore" : "Ignore", actions);
      bool const nowIgnored = isIgnored(f);
      connect(ignButton, &QPushButton::clicked, this, [this, uid, nowIgnored] { ignoreUid(uid, !nowIgnored); });
      for (QWidget* b : { static_cast<QWidget*>(jump), static_cast<QWidget*>(fix), static_cast<QWidget*>(ignButton) })
        b->setFixedHeight(22);
      jump->setMinimumWidth(48);
      ignButton->setMinimumWidth(70);
      row->addWidget(jump);
      row->addWidget(fix);
      row->addWidget(ignButton);
      _list->setItemWidget(item, ColActions, actions);
    }
    _list->setSortingEnabled(true);
    for (int c : { ColKind, ColTile, ColPos, ColValue, ColActions })
      _list->resizeColumnToContents(c);
    _list->setColumnWidth(ColActions, std::max(_list->columnWidth(ColActions), 200));
    _list->setColumnWidth(ColKind, std::max(_list->columnWidth(ColKind), 100));
    QString text = QString("%1 finding(s) shown").arg(shown);
    if (hidden)
      text += QString(", %1 more not listed (fix or ignore some, or check fewer tiles)").arg(hidden);
    if (ignored && !_showIgnored->isChecked())
      text += QString(", %1 ignored hidden").arg(ignored);
    text += QString(" | ignore list: %1 entr%2").arg(_ignore.size()).arg(_ignore.size() == 1 ? "y" : "ies");
    _listLabel->setText(text);
  }

  void MapCheckPanel::recheck(std::uint32_t uid)
  {
    // the pairs it is part of are tested again too
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
    for (auto const& f : _findings)
      if (f.pair && (f.uid == uid || f.uid2 == uid))
        pairs.emplace_back(f.uid, f.uid2);
    _findings.erase(std::remove_if(_findings.begin(), _findings.end(), [uid](auto const& f)
    {
      return f.uid == uid || (f.pair && f.uid2 == uid);
    }), _findings.end());
    World* w = world();
    SceneObject* obj = w ? w->getObjectInstance(uid) : nullptr;
    if (!obj)
      return;
    auto ctx = context();
    ctx.gatherAround(obj, 4.f);
    for (auto& f : MapCheck::checkObject(ctx, obj, MapCheck::globalSettings()))
      _findings.push_back(std::move(f));
    for (auto const& [a, b] : pairs)
    {
      SceneObject* oa = w->getObjectInstance(a);
      SceneObject* ob = w->getObjectInstance(b);
      if (oa && ob && oa->which() == eWMO && ob->which() == eWMO)
        if (auto fd = _overlap.checkPair(static_cast<WMOInstance*>(oa), static_cast<WMOInstance*>(ob), MapCheck::globalSettings()))
          _findings.push_back(std::move(*fd));
    }
  }

  MapCheck::Finding const* MapCheckPanel::findPair(std::uint32_t a, std::uint32_t b) const
  {
    for (auto const& f : _findings)
      if (samePair(f, a, b))
        return &f;
    return nullptr;
  }

  void MapCheckPanel::ignorePair(std::uint32_t a, std::uint32_t b, bool ignore)
  {
    World* w = world();
    if (!w)
      return;
    for (auto const& f : _findings)
      if (samePair(f, a, b))
      {
        if (ignore)
          _ignore.addPair(int(w->getMapID()), f.uid, f.model, f.uid2, f.model2, MapCheck::kindId(f.kind));
        else
          _ignore.removePair(int(w->getMapID()), f.uid, f.model, f.uid2, f.model2, MapCheck::kindId(f.kind));
      }
    _ignore.save();
    rebuildList();
  }

  int MapCheckPanel::selectPair(std::uint32_t a, std::uint32_t b)
  {
    World* w = world();
    if (!w)
      return 0;
    // object mode first: switching the editing mode clears the selection
    if ((w->getObjectInstance(a) || w->getObjectInstance(b)) && _view->get_editing_mode() != editing_mode::object)
      _view->set_editing_mode(editing_mode::object);
    w->reset_selection();
    int n = 0;
    for (std::uint32_t uid : { a, b })
      if (SceneObject* obj = w->getObjectInstance(uid))
      {
        w->add_to_selection(obj);
        ++n;
      }
    auto selection = w->current_selection();
    emit _view->selectionUpdated(selection);
    if (auto const* f = findPair(a, b))
      _status->setText(QString("%1 (%2) x %3 (%4): %5").arg(fileName(f->model)).arg(f->uid).arg(fileName(f->model2)).arg(f->uid2)
                         .arg(QString::fromStdString(f->detail)));
    return n;
  }

  void MapCheckPanel::jumpToPair(std::uint32_t a, std::uint32_t b)
  {
    World* w = world();
    if (!w)
      return;
    MapCheck::Finding const* f = findPair(a, b);
    SceneObject* oa = w->getObjectInstance(a);
    SceneObject* ob = w->getObjectInstance(b);
    if (!f && !(oa && ob))
      return;
    glm::vec3 target = f ? f->pos : glm::vec3(0.f);
    float size = 30.f;
    bool inside = false;   // one box holds the other (a building inside a building): look from close by, inside
    if (oa && ob)
    {
      auto const& ea = oa->getExtents();
      auto const& eb = ob->getExtents();
      if (!f)
        target = ((ea[0] + ea[1]) * 0.5f + (eb[0] + eb[1]) * 0.5f) * 0.5f;
      size = std::clamp(std::min(glm::length(ea[1] - ea[0]), glm::length(eb[1] - eb[0])), 12.f, 80.f);
      auto holds = [](std::array<glm::vec3, 2> const& o, std::array<glm::vec3, 2> const& i)
      {
        return glm::all(glm::lessThanEqual(o[0], i[0])) && glm::all(glm::greaterThanEqual(o[1], i[1]));
      };
      inside = holds(ea, eb) || holds(eb, ea);
    }
    float const dist = inside ? size * 0.6f : size, height = inside ? size * 0.15f : size * 0.6f;
    _view->_camera.position = glm::vec3(target.x, target.y + height, target.z - dist);
    _view->_camera.yaw(math::degrees(0.f));
    _view->_camera.pitch(math::degrees(std::atan2(height, dist) * 57.29578f));
    _view->setCameraDirty();
    if (selectPair(a, b) < 2)
    {
      // the tiles load as the camera arrives: select once both are there (up to 20 s)
      auto* poll = new QTimer(this);
      auto tries = std::make_shared<int>(0);
      connect(poll, &QTimer::timeout, this, [this, poll, tries, a, b]
      {
        if (selectPair(a, b) >= 2 || ++*tries > 100)
        {
          poll->stop();
          poll->deleteLater();
        }
      });
      poll->start(200);
    }
  }

  void MapCheckPanel::setShowIgnored(bool on)
  {
    if (_showIgnored->isChecked() != on)
    {
      QSignalBlocker const blocker(_showIgnored);
      _showIgnored->setChecked(on);
    }
    rebuildList();
  }

  void MapCheckPanel::ignoreUid(std::uint32_t uid, bool ignore)
  {
    World* w = world();
    if (!w)
      return;
    for (auto const& f : _findings)
      if (f.uid == uid && !f.pair)
      {
        if (ignore)
          _ignore.add(int(w->getMapID()), f.uid, f.model, MapCheck::kindId(f.kind));
        else
          _ignore.remove(int(w->getMapID()), f.uid, f.model, MapCheck::kindId(f.kind));
      }
    _ignore.save();
    rebuildList();
  }

  bool MapCheckPanel::fixUid(std::uint32_t uid, int fix, std::string* report)
  {
    World* w = world();
    if (!w)
      return false;
    auto it = std::find_if(_findings.begin(), _findings.end(), [uid](auto const& f) { return f.uid == uid && !f.pair; });
    SceneObject* obj = w->getObjectInstance(uid);
    if (it == _findings.end() && (fix < 0 || !obj))
    {
      // the default fix needs a finding; a named fix works on any loaded object
      if (report)
        *report = obj ? "not a finding of the last check" : "object not loaded";
      return false;
    }
    MapCheck::Finding f;
    if (it != _findings.end())
      f = *it;
    else
    {
      f.uid = uid;
      f.model = MapCheck::modelPath(obj);
    }
    if (!obj)
    {
      // its tile was unloaded after the scan: load it again (the fix marks it changed, so it stays)
      MapTile* tile = w->mapIndex.loadTile(TileIndex(std::size_t(f.tileX), std::size_t(f.tileZ)));
      if (tile)
        tile->wait_until_loaded();
      obj = w->getObjectInstance(uid);
      if (obj)
        obj->instance_model()->wait_until_loaded();
    }
    if (!obj)
    {
      if (report)
        *report = "object not loaded";
      return false;
    }
    MapCheck::FixKind const kind = fix < 0 ? (f.fixes.empty() ? MapCheck::FixKind::Rest : f.fixes.front()) : MapCheck::FixKind(fix);
    if (NOGGIT_CUR_ACTION)
      NOGGIT_ACTION_MGR->endAction();
    NOGGIT_ACTION_MGR->beginAction(_view, Noggit::ActionFlags::eOBJECTS_TRANSFORMED);
    auto ctx = context();
    std::string text;
    bool const done = MapCheck::applyFix(ctx, obj, kind, MapCheck::globalSettings(), &text);
    NOGGIT_ACTION_MGR->endAction();
    if (report)
      *report = std::string(MapCheck::fixLabel(kind)) + ": " + text;
    _status->setText(QString("%1 (%2): %3").arg(fileName(f.model)).arg(uid).arg(QString::fromStdString(text)));
    recheck(uid);
    rebuildList();
    return done;
  }

  int MapCheckPanel::fixAllShown()
  {
    World* w = world();
    if (!w)
      return 0;
    std::vector<std::pair<std::uint32_t, MapCheck::FixKind>> todo;
    std::set<std::uint32_t> uids;
    for (auto const& f : _findings)
      if (!f.pair && !isIgnored(f) && uids.insert(f.uid).second)   // pairs have no auto-fix
        todo.emplace_back(f.uid, f.fixes.empty() ? MapCheck::FixKind::Rest : f.fixes.front());
    if (todo.empty())
      return 0;
    if (NOGGIT_CUR_ACTION)
      NOGGIT_ACTION_MGR->endAction();
    NOGGIT_ACTION_MGR->beginAction(_view, Noggit::ActionFlags::eOBJECTS_TRANSFORMED);
    int fixed = 0;
    auto ctx = context();
    for (auto const& [uid, kind] : todo)
      if (SceneObject* obj = w->getObjectInstance(uid))
        if (MapCheck::applyFix(ctx, obj, kind, MapCheck::globalSettings()))
          ++fixed;
    NOGGIT_ACTION_MGR->endAction();
    for (auto const& [uid, kind] : todo)
      recheck(uid);
    rebuildList();
    _status->setText(QString("Fixed %1 of %2 object(s) (one undo step).").arg(fixed).arg(todo.size()));
    return fixed;
  }

  int MapCheckPanel::selectAllShown()
  {
    World* w = world();
    if (!w)
      return 0;
    // object mode first: switching the editing mode clears the selection
    if (_view->get_editing_mode() != editing_mode::object)
      _view->set_editing_mode(editing_mode::object);
    w->reset_selection();
    int n = 0;
    std::set<std::uint32_t> uids;
    for (auto const& f : _findings)
      if (_showIgnored->isChecked() || !isIgnored(f))
        for (std::uint32_t uid : { f.uid, f.uid2 })
        {
          if ((uid == f.uid2 && !f.pair) || !uids.insert(uid).second)
            continue;
          if (SceneObject* obj = w->getObjectInstance(uid))
          {
            w->add_to_selection(obj);
            ++n;
          }
        }
    auto selection = w->current_selection();
    emit _view->selectionUpdated(selection);
    _status->setText(QString("Selected %1 object(s).").arg(n));
    return n;
  }

  void MapCheckPanel::jumpTo(std::uint32_t uid)
  {
    World* w = world();
    if (!w)
      return;
    auto it = std::find_if(_findings.begin(), _findings.end(), [uid](auto const& f) { return f.uid == uid; });
    SceneObject* obj = w->getObjectInstance(uid);
    glm::vec3 target = obj ? obj->pos : (it != _findings.end() ? it->pos : glm::vec3(0.f));
    if (!obj && it == _findings.end())
      return;
    float size = 10.f;
    if (obj)
    {
      auto const& e = obj->getExtents();
      size = std::clamp(glm::length(e[1] - e[0]), 6.f, 120.f);
      target = (e[0] + e[1]) * 0.5f;
    }
    float const dist = size * 1.4f, height = size * 0.7f;
    _view->_camera.position = glm::vec3(target.x, target.y + height, target.z - dist);
    _view->_camera.yaw(math::degrees(0.f));
    _view->_camera.pitch(math::degrees(std::atan2(height, dist) * 57.29578f));
    _view->setCameraDirty();
    _view->set_editing_mode(editing_mode::object);

    auto select = [this, uid]() -> bool
    {
      World* w2 = world();
      SceneObject* o = w2 ? w2->getObjectInstance(uid) : nullptr;
      if (!o)
        return false;
      w2->reset_selection();
      w2->add_to_selection(o);
      auto selection = w2->current_selection();
      emit _view->selectionUpdated(selection);
      return true;
    };
    if (!select())
    {
      // the tile loads as the camera arrives: select once the object is there (up to 20 s)
      auto* poll = new QTimer(this);
      auto tries = std::make_shared<int>(0);
      connect(poll, &QTimer::timeout, this, [poll, tries, select]
      {
        if (select() || ++*tries > 100)
        {
          poll->stop();
          poll->deleteLater();
        }
      });
      poll->start(200);
    }
  }

  int MapCheckPanel::restSelection()
  {
    World* w = world();
    if (!w || !w->has_selection())
      return 0;
    if (NOGGIT_CUR_ACTION)
      NOGGIT_ACTION_MGR->endAction();
    NOGGIT_ACTION_MGR->beginAction(_view, Noggit::ActionFlags::eOBJECTS_TRANSFORMED);
    auto ctx = context();
    int n = 0;
    for (SceneObject* obj : w->get_selected_objects())
      if (MapCheck::restObject(ctx, obj, MapCheck::globalSettings()))
        ++n;
    NOGGIT_ACTION_MGR->endAction();
    w->update_selection_pivot();
    _status->setText(QString("Rested %1 selected object(s).").arg(n));
    return n;
  }

  int MapCheckPanel::alignSelection(int upright)
  {
    World* w = world();
    if (!w || !w->has_selection())
      return 0;
    if (NOGGIT_CUR_ACTION)
      NOGGIT_ACTION_MGR->endAction();
    NOGGIT_ACTION_MGR->beginAction(_view, Noggit::ActionFlags::eOBJECTS_TRANSFORMED);
    auto ctx = context();
    int n = 0;
    for (SceneObject* obj : w->get_selected_objects())
      if (MapCheck::alignObject(ctx, obj, MapCheck::globalSettings(), upright))
        ++n;
    NOGGIT_ACTION_MGR->endAction();
    w->update_selection_pivot();
    emit _view->rotationChanged();
    _status->setText(QString("Aligned %1 selected object(s).").arg(n));
    return n;
  }
}
