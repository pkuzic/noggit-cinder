// This file is part of Noggit3, licensed under GNU General Public License (version 3).
//
// Everwood "Map Check": finds objects that do not sit on the ground (floating, partly floating, buried) and fixes
// them (rest, settle, align to terrain), plus "objects follow the ground" for the terrain sculpt tools. The analysis
// lives here, without any widget; the dock panel is noggit/ui/MapCheckPanel. See EVERWOOD-MODE.md "Map Check".
//
// Coordinates are Noggit's (y up) unless a name says wow.
//
// Adding a check type: add a Kind, a CheckType entry in checkTypes() and either a branch in checkObject (one object)
// or a pass of its own over the tile (as the WMO overlap pass in MapCheckPanel::processTile does); its fixes are
// FixKind values handled in applyFix. Pair findings (two objects, e.g. WMO overlap) set Finding::pair.
#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class World;
class SceneObject;
class MapView;
class WMOInstance;

namespace Noggit::Everwood
{
  class EverwoodLayer;
}

namespace Noggit::MapCheck
{
  // What a finding is. Values are stored in the ignore file by name (kindId), never by number.
  enum class Kind
  {
    Floating = 0,
    PartlyFloating = 1,
    Buried = 2,
    WmoOverlap = 3,                    // pair: two WMOs whose geometry cuts into each other
    DuplicateWmo = 4,                  // pair: the same WMO twice at the same place
  };

  char const* kindId(Kind kind);      // "floating", "partly_floating", "buried", "wmo_overlap", "duplicate_wmo"
  char const* kindLabel(Kind kind);   // "Floating", "Partly floating", "Buried", "WMO overlap", "Duplicate WMO"

  enum class FixKind
  {
    Rest = 0,     // drop (or lift) until the base touches its support, rotation kept
    Settle = 1,   // lower until the largest gap under the base is within tolerance
    Align = 2,    // tilt to the ground under the footprint (max tilt, keep-upright rule), then rest
  };
  char const* fixLabel(FixKind fix);

  // A check type the panel offers (one checkbox each). Lane B appends to this list.
  struct CheckType
  {
    std::string id;
    std::string label;
    bool defaultOn;
  };
  std::vector<CheckType> const& checkTypes();

  struct Settings
  {
    float tolerance = 0.3f;          // yd: a base sample within this of its support touches it ("hover threshold")
    float partialFraction = 0.2f;    // share of the footprint that must hang for "partly floating"
    float buriedDepth = 2.0f;        // yd: sunk deeper than this at every sample = "buried"
    bool checkFloating = true;
    bool checkPartly = true;
    bool checkBuried = false;        // off by default: many rocks are sunk on purpose
    bool checkOverlap = true;        // WMO overlap (pairs)
    bool checkDuplicate = true;      // duplicate WMO (pairs)
    float overlapTolerance = 0.2f;   // yd: WMOs cutting into each other by no more than this only touch
    bool includeM2 = true;
    bool includeWmo = true;
    float maxTiltDeg = 30.f;         // Align: steeper ground clamps to this
    int uprightMode = 0;             // Align: 0 by model name (plants upright), 1 always upright, 2 never upright
    // Models whose path contains one of these (';'-separated, case-insensitive) are never reported: things that
    // hang or fly on purpose (birds, banners, lanterns, chains, wall torches, effects).
    std::string skipPatterns = defaultSkipPatterns();
    static std::string defaultSkipPatterns();
  };

  // Plants (path contains tree/bush/plant/shrub/flower/fern/grass/palm/vine/reed/cactus/mushroom/lamp/torch):
  // they stay upright when aligned and never count as support for other objects.
  bool isPlantPath(std::string const& path);
  bool isSkippedPath(std::string const& path, std::string const& patterns);
  bool keepUpright(std::string const& path, int uprightMode);

  std::string modelPath(SceneObject* obj);

  // The object's base: sample points across the bottom of its geometry (world, Noggit axes). See EVERWOOD-MODE.md.
  struct Footprint
  {
    bool valid = false;
    std::vector<glm::vec3> samples;
    float minY = 0.f;                // the lowest sample
    float height = 0.f;              // geometry height (lowest to highest vertex)
    float diameter = 0.f;            // horizontal size of the base
    glm::vec2 center{ 0.f };         // xz centre of the base
  };
  Footprint footprint(SceneObject* obj);

  enum SupportSource { SrcNone = 0, SrcTerrain = 1, SrcVoxel = 2, SrcWmo = 3, SrcM2 = 4, SrcWater = 5 };

  // Support queries for one area: the terrain, the Everwood voxel ground (where it replaces the terrain), WMO
  // geometry (floors, bridges) and other M2s (crates, tables; plants never support). Candidates are gathered once by
  // gather(); the instance pointers are only valid until tiles load or unload, so gather again per batch.
  class SupportContext
  {
  public:
    SupportContext(World* world, Everwood::EverwoodLayer* layer);

    // Every loaded instance whose box overlaps the xz rectangle [lo, hi] (Noggit axes).
    void gather(glm::vec2 lo, glm::vec2 hi);
    void gatherAround(SceneObject* obj, float margin = 2.f);

    // Highest support under p (the surface at or below p.y + window; the terrain at any height, so a buried base
    // gets a negative gap). terrainOnly: only terrain / voxel ground (follow-ground).
    std::optional<float> support(glm::vec3 const& p, SceneObject* self, int* source = nullptr, bool terrainOnly = false);

    std::optional<float> terrainHeight(float x, float z);
    // The ADT liquid surface (water, lava...) at (x, z), when the chunk has liquid there.
    std::optional<float> liquidHeight(float x, float z);
    World* world() const { return _world; }
    Everwood::EverwoodLayer* layer() const { return _layer; }

  private:
    struct Candidate
    {
      SceneObject* obj;
      glm::vec3 lo, hi;
      bool wmo;
      bool plant;
      std::vector<std::pair<glm::vec3, glm::vec3>> indoor;   // WMO: the world boxes of its indoor groups
    };
    World* _world;
    Everwood::EverwoodLayer* _layer;
    std::vector<Candidate> _candidates;
  };

  struct Evaluation
  {
    bool valid = false;
    int samples = 0;
    int touching = 0;
    int hanging = 0;
    int unsupported = 0;             // samples with nothing at all below them (ADT hole, no WMO): left out
    float minGap = 0.f;              // smallest gap (negative = sunk); the hover height when nothing touches
    float maxGap = 0.f;              // largest gap of a sample with support
    float maxHang = 0.f;             // largest gap of a hanging sample
    float fraction = 0.f;            // hanging / samples with support
    float buried = 0.f;              // smallest sink depth over all samples (> 0 = every sample is sunk)
    bool noGround = false;           // no sample has any support below it
    int restSource = SrcNone;        // what the best-touching sample stands on
  };
  Evaluation evaluate(SupportContext& ctx, SceneObject* obj, Footprint const& fp, Settings const& s);

  struct Finding
  {
    Kind kind = Kind::Floating;
    std::uint32_t uid = 0;
    std::string model;
    bool wmo = false;
    int tileX = 0, tileZ = 0;
    glm::vec3 pos{ 0.f };            // Noggit axes (the instance position)
    float value = 0.f;               // hover height / largest gap / sink depth
    float fraction = 0.f;            // partly floating: share of the footprint that hangs
    std::vector<FixKind> fixes;      // the first is the default "Fix"
    std::string detail;
    // Pair findings (WMO overlap / duplicate): uid / model is the lower uid, uid2 / model2 the other one; pos is the
    // deepest intersection point (Jump goes there and selects both). They have no fixes.
    bool pair = false;
    std::uint32_t uid2 = 0;
    std::string model2;
  };

  // The findings for one object (empty when it is fine or not loaded).
  std::vector<Finding> checkObject(SupportContext& ctx, SceneObject* obj, Settings const& s);

  // ---- WMO overlap (pairs). See EVERWOOD-MODE.md "Map Check", WMO overlap.
  // Penetration depth (a sampled minimum translation distance): sample points on A's triangles inside the two boxes'
  // overlap; a point is "inside B" when rays from it in 18 directions hit B's triangles in all but at most 2 (an
  // open door or window may let a ray out). Along each direction d, A must move as far as the largest distance from
  // one of its inside points to where the ray along d leaves B for good (the last hit), and B's points inside A must
  // move the same along -d. The depth is the smallest of those over the 18 directions; Jump goes to the point that
  // needs it. Depth <= overlapTolerance = touching.
  class OverlapChecker
  {
  public:
    OverlapChecker();
    ~OverlapChecker();
    // The finding for this pair (lower uid first in the result), or nullopt when they do not overlap.
    std::optional<Finding> checkPair(WMOInstance* a, WMOInstance* b, Settings const& s);
    // The loaded WMOs with a higher uid than `a` whose box overlaps a's box (+ tolerance): the pairs `a` owns.
    static std::vector<WMOInstance*> partners(World* world, WMOInstance* a, Settings const& s);
    // Whether this WMO takes part in the overlap check (loaded, not skipped by the skip patterns, not a preview).
    static bool eligible(WMOInstance* w, Settings const& s);
    void clear();

    struct Stats
    {
      int pairs = 0;                 // pairs whose real geometry was tested
      int meshes = 0;                // instances whose triangles were transformed
      long long triangles = 0;       // triangles transformed
      long long samples = 0;         // sample points tested
      long long rays = 0;
      double meshMs = 0, testMs = 0;
    };
    Stats stats;

  private:
    struct Mesh;
    Mesh const* mesh(WMOInstance* w);
    std::unordered_map<std::uint32_t, std::unique_ptr<Mesh>> _meshes;
    long long _cachedTriangles = 0;
  };

  // ---- fixes: call with an open Noggit action (the caller begins / ends it); they register the transform, move
  // the object through the normal path (tiles marked changed, Ctrl+Z restores). Return false when nothing was done.
  // `report` gets a short line (e.g. "settled 1.2 yd, other side sinks 0.4 yd").
  bool applyFix(SupportContext& ctx, SceneObject* obj, FixKind fix, Settings const& s, std::string* report = nullptr);
  bool restObject(SupportContext& ctx, SceneObject* obj, Settings const& s, std::string* report = nullptr);
  bool settleObject(SupportContext& ctx, SceneObject* obj, Settings const& s, std::string* report = nullptr);
  // upright: -1 = the settings' rule, 0 = tilt, 1 = keep upright.
  bool alignObject(SupportContext& ctx, SceneObject* obj, Settings const& s, int upright = -1, std::string* report = nullptr);
  // Tilt of the object's up axis from vertical, degrees.
  float tiltDegrees(SceneObject* obj);

  // The settings the panel shows (follow-ground and the object tool's Align / Rest read them too).
  Settings& globalSettings();

  // The Everwood voxel layer of the open map (null without EverwoodMode). The Everwood tool registers it.
  void setActiveLayer(World* world, Everwood::EverwoodLayer* layer);
  void releaseActiveLayer(Everwood::EverwoodLayer* layer);
  Everwood::EverwoodLayer* activeLayer(World* world);

  // ---- objects follow the ground while sculpting
  bool followGroundEnabled();
  void setFollowGroundEnabled(bool on);
  void addFollowGroundListener(void* owner, std::function<void(bool)> fn);
  void removeFollowGroundListener(void* owner);

  // Wraps one terrain edit (one dab of raise / lower / flatten / smooth / stamp, or one voxel edit). Objects whose
  // base rested on the terrain / voxel ground when the stroke first reached them keep their gap to it (they move
  // vertically with the ground); the rest are left alone. Needs an open Noggit action (the stroke's): the moves join
  // its undo step. center/radius: the brush (Noggit axes); m2 / wmo: which kinds follow.
  void followGroundEdit(World* world, Everwood::EverwoodLayer* layer, glm::vec3 const& center, float radius
                        , bool m2, bool wmo, std::function<void()> const& edit);
  // Objects moved by follow-ground since the counter was last read (smoke / status).
  int takeFollowMoves();

  // ---- ignore list: <project>/everwood/mapcheck_ignore.json, keyed by uid + model path (+ kind, + map)
  class IgnoreList
  {
  public:
    void load(std::string const& projectPath);
    bool save() const;
    bool contains(int mapId, std::uint32_t uid, std::string const& model, std::string const& kind) const;
    void add(int mapId, std::uint32_t uid, std::string const& model, std::string const& kind);
    void remove(int mapId, std::uint32_t uid, std::string const& model, std::string const& kind);
    // Pair entries (WMO overlap): keyed by both uid + model path, in either order, + kind (+ map).
    bool containsPair(int mapId, std::uint32_t uid, std::string const& model, std::uint32_t uid2, std::string const& model2
                      , std::string const& kind) const;
    void addPair(int mapId, std::uint32_t uid, std::string const& model, std::uint32_t uid2, std::string const& model2
                 , std::string const& kind);
    void removePair(int mapId, std::uint32_t uid, std::string const& model, std::uint32_t uid2, std::string const& model2
                    , std::string const& kind);
    // Any finding: a pair finding by its pair key, the others by uid + model + kind.
    bool contains(int mapId, Finding const& f) const;
    size_t size() const { return _entries.size(); }
    std::string const& path() const { return _path; }

  private:
    struct Entry
    {
      int map;
      std::uint32_t uid;
      std::string model;
      std::string kind;
      bool pair = false;             // uid2 / model2 are set (written to the file only for pair entries)
      std::uint32_t uid2 = 0;
      std::string model2;
    };
    bool matchPair(Entry const& e, int mapId, std::uint32_t uid, std::string const& model, std::uint32_t uid2
                   , std::string const& model2, std::string const& kind) const;
    std::string _path;
    std::vector<Entry> _entries;
  };
}
