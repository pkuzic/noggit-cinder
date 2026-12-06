// This file is part of Noggit3, licensed under GNU General Public License (version 3).

#include <noggit/everwood/MapCheck.hpp>

#include <noggit/Action.hpp>
#include <noggit/ActionManager.hpp>
#include <noggit/MapChunk.h>
#include <noggit/ChunkWater.hpp>
#include <noggit/liquid_layer.hpp>
#include <noggit/MapHeaders.h>
#include <noggit/MapTile.h>
#include <noggit/Model.h>
#include <noggit/ModelInstance.h>
#include <noggit/TileIndex.hpp>
#include <noggit/WMO.h>
#include <noggit/WMOInstance.h>
#include <noggit/World.h>
#include <noggit/everwood/EverwoodLayer.hpp>
#include <math/ray.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/euler_angles.hpp>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QSettings>
#include <QtCore/QString>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>

namespace Noggit::MapCheck
{
  namespace
  {
    constexpr float WINDOW = 1.0f;          // yd: a WMO / M2 surface up to this far above a base sample still supports it
    constexpr float WMO_MAX_SIZE = 256.f;   // yd: larger WMOs (cities, terrain-like WMOs) are not checked themselves
    constexpr float NO_GROUND = 999.f;
    constexpr float WATER_DEPTH = 3.0f;     // yd: base points this far under a liquid surface float in it
    constexpr float DEG = 57.2957795f;

    std::string lower(std::string s)
    {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      std::replace(s.begin(), s.end(), '\\', '/');
      return s;
    }

    bool finished(SceneObject* obj)
    {
      if (!obj || !obj->finishedLoading())
        return false;
      if (obj->which() == eMODEL)
        return !static_cast<ModelInstance*>(obj)->model->loading_failed();
      return !static_cast<WMOInstance*>(obj)->wmo->loading_failed();
    }

    // Moves an object through the normal path: registered in the open action, tiles re-referenced and marked changed.
    void moveObject(World* world, SceneObject* obj, glm::vec3 const& pos)
    {
      world->set_model_pos(obj, pos, true);
    }
  }

  // ------------------------------------------------------------------------------------------------- names
  char const* kindId(Kind kind)
  {
    switch (kind)
    {
      case Kind::Floating: return "floating";
      case Kind::PartlyFloating: return "partly_floating";
      case Kind::Buried: return "buried";
    }
    return "unknown";
  }

  char const* kindLabel(Kind kind)
  {
    switch (kind)
    {
      case Kind::Floating: return "Floating";
      case Kind::PartlyFloating: return "Partly floating";
      case Kind::Buried: return "Buried";
    }
    return "?";
  }

  char const* fixLabel(FixKind fix)
  {
    switch (fix)
    {
      case FixKind::Rest: return "Rest on ground";
      case FixKind::Settle: return "Settle";
      case FixKind::Align: return "Align to terrain";
    }
    return "?";
  }

  std::vector<CheckType> const& checkTypes()
  {
    static std::vector<CheckType> const types{
      { "floating", "Floating (base does not touch support)", true },
      { "partly_floating", "Partly floating (part of the base hangs)", true },
      { "buried", "Buried (sunk at every sample)", false },
    };
    return types;
  }

  bool isPlantPath(std::string const& path)
  {
    static char const* const words[] = { "tree", "bush", "plant", "shrub", "flower", "fern", "grass", "palm", "vine"
                                       , "reed", "cactus", "mushroom", "lamp", "torch" };
    std::string const p = lower(path);
    for (char const* w : words)
      if (p.find(w) != std::string::npos)
        return true;
    return false;
  }

  std::string Settings::defaultSkipPatterns()
  {
    return "critter;bird;butterfl;firefl;banner;lantern;chain;hanging;torch;lights/;cloud;smoke;fog;spell;_fx;sky";
  }

  bool isSkippedPath(std::string const& path, std::string const& patterns)
  {
    std::string const p = lower(path);
    size_t start = 0;
    while (start <= patterns.size())
    {
      size_t const end = std::min(patterns.find(';', start), patterns.size());
      std::string word = lower(patterns.substr(start, end - start));
      word.erase(0, word.find_first_not_of(' '));
      word.erase(word.find_last_not_of(' ') + 1);
      if (!word.empty() && p.find(word) != std::string::npos)
        return true;
      start = end + 1;
    }
    return false;
  }

  bool keepUpright(std::string const& path, int uprightMode)
  {
    if (uprightMode == 1)
      return true;
    if (uprightMode == 2)
      return false;
    return isPlantPath(path);
  }

  std::string modelPath(SceneObject* obj)
  {
    if (!obj)
      return {};
    if (obj->which() == eMODEL)
      return static_cast<ModelInstance*>(obj)->model->file_key().filepath();
    return static_cast<WMOInstance*>(obj)->wmo->file_key().filepath();
  }

  Settings& globalSettings()
  {
    static Settings settings;
    return settings;
  }

  namespace
  {
    World* g_layerWorld = nullptr;
    Everwood::EverwoodLayer* g_layer = nullptr;
  }

  void setActiveLayer(World* world, Everwood::EverwoodLayer* layer)
  {
    g_layerWorld = world;
    g_layer = layer;
  }

  void releaseActiveLayer(Everwood::EverwoodLayer* layer)
  {
    if (g_layer == layer)
    {
      g_layerWorld = nullptr;
      g_layer = nullptr;
    }
  }

  Everwood::EverwoodLayer* activeLayer(World* world)
  {
    return world && world == g_layerWorld ? g_layer : nullptr;
  }

  // --------------------------------------------------------------------------------------------- footprint
  namespace
  {
    // Band above the lowest point that still counts as "the base", by object kind.
    float baseBand(float height, bool plant, bool wmo)
    {
      if (plant)
        return std::clamp(0.05f * height, 0.3f, 0.6f);
      if (wmo)
        return std::clamp(0.25f * height, 0.5f, 4.f);
      return std::clamp(0.25f * height, 0.4f, 3.f);
    }

    // The lowest point per cell of a G x G grid over the points' xz box.
    std::vector<glm::vec3> gridLowest(std::vector<glm::vec3> const& pts, int G)
    {
      glm::vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
      for (auto const& p : pts)
      {
        lo = glm::min(lo, glm::vec2(p.x, p.z));
        hi = glm::max(hi, glm::vec2(p.x, p.z));
      }
      glm::vec2 const size = glm::max(hi - lo, glm::vec2(1e-3f));
      std::vector<int> best(size_t(G * G), -1);
      for (size_t i = 0; i < pts.size(); ++i)
      {
        int const gx = std::clamp(int((pts[i].x - lo.x) / size.x * float(G)), 0, G - 1);
        int const gz = std::clamp(int((pts[i].z - lo.y) / size.y * float(G)), 0, G - 1);
        int& b = best[size_t(gz * G + gx)];
        if (b < 0 || pts[i].y < pts[size_t(b)].y)
          b = int(i);
      }
      std::vector<glm::vec3> out;
      for (int b : best)
        if (b >= 0)
          out.push_back(pts[size_t(b)]);
      return out;
    }

    void finishFootprint(Footprint& fp)
    {
      if (fp.samples.empty())
        return;
      glm::vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
      fp.minY = std::numeric_limits<float>::max();
      for (auto const& p : fp.samples)
      {
        lo = glm::min(lo, glm::vec2(p.x, p.z));
        hi = glm::max(hi, glm::vec2(p.x, p.z));
        fp.minY = std::min(fp.minY, p.y);
      }
      fp.center = (lo + hi) * 0.5f;
      fp.diameter = glm::length(hi - lo);
      fp.valid = true;
    }

    Footprint m2Footprint(ModelInstance* mi)
    {
      Footprint fp;
      auto const& verts = mi->model->vertexData();
      if (verts.empty())
        return fp;
      mi->ensureExtents();
      glm::mat4x4 const m = mi->transformMatrix();
      std::vector<glm::vec3> world;
      world.reserve(verts.size());
      float minY = std::numeric_limits<float>::max(), maxY = std::numeric_limits<float>::lowest();
      for (auto const& v : verts)
      {
        glm::vec3 const w(m * glm::vec4(v.position, 1.f));
        if (!std::isfinite(w.x) || !std::isfinite(w.y) || !std::isfinite(w.z))
          continue;
        world.push_back(w);
        minY = std::min(minY, w.y);
        maxY = std::max(maxY, w.y);
      }
      if (world.empty())
        return fp;
      fp.height = maxY - minY;
      float const band = baseBand(fp.height, isPlantPath(mi->model->file_key().filepath()), false);
      std::vector<glm::vec3> base;
      for (auto const& w : world)
        if (w.y <= minY + band)
          base.push_back(w);
      fp.samples = gridLowest(base, 5);
      finishFootprint(fp);
      return fp;
    }

    Footprint wmoFootprint(WMOInstance* wi)
    {
      Footprint fp;
      auto const& ext = wi->getExtents();
      glm::vec3 const lo = ext[0], hi = ext[1];
      if (std::max(hi.x - lo.x, hi.z - lo.z) > WMO_MAX_SIZE)
        return fp;
      // The WMO's underside: rays straight up from below its box, the first hit per grid point.
      std::vector<glm::vec3> bottoms;
      for (int G : { 7, 15 })
      {
        bottoms.clear();
        for (int gz = 0; gz < G; ++gz)
          for (int gx = 0; gx < G; ++gx)
          {
            float const x = lo.x + (float(gx) + 0.5f) / float(G) * (hi.x - lo.x);
            float const z = lo.z + (float(gz) + 0.5f) / float(G) * (hi.z - lo.z);
            float const y0 = lo.y - 1.f;
            math::ray const ray(glm::vec3(x, y0, z), glm::vec3(0.f, 1.f, 0.f));
            selection_result hits;
            wi->intersect(ray, &hits, true, true, false);
            float best = std::numeric_limits<float>::max();
            for (auto const& h : hits)
              if (h.first >= 0.f)
                best = std::min(best, h.first);
            if (best < std::numeric_limits<float>::max())
              bottoms.emplace_back(x, y0 + best, z);
          }
        if (bottoms.size() >= 3)
          break;
      }
      if (bottoms.empty())
        return fp;
      float minY = std::numeric_limits<float>::max();
      for (auto const& b : bottoms)
        minY = std::min(minY, b.y);
      fp.height = hi.y - minY;
      float const band = baseBand(fp.height, false, true);
      for (auto const& b : bottoms)
        if (b.y <= minY + band)
          fp.samples.push_back(b);
      finishFootprint(fp);
      return fp;
    }
  }

  Footprint footprint(SceneObject* obj)
  {
    if (!finished(obj))
      return {};
    if (obj->which() == eMODEL)
      return m2Footprint(static_cast<ModelInstance*>(obj));
    return wmoFootprint(static_cast<WMOInstance*>(obj));
  }

  // ----------------------------------------------------------------------------------------------- support
  SupportContext::SupportContext(World* world, Everwood::EverwoodLayer* layer)
    : _world(world)
    , _layer(layer)
  {
  }

  void SupportContext::gather(glm::vec2 lo, glm::vec2 hi)
  {
    _candidates.clear();
    auto add = [&](SceneObject* obj, bool wmo)
    {
      if (obj->chunk_mover_preview || !finished(obj))
        return;
      auto const& e = obj->getExtents();
      if (e[1].x < lo.x || e[0].x > hi.x || e[1].z < lo.y || e[0].z > hi.y)
        return;
      Candidate c{ obj, e[0], e[1], wmo, !wmo && isPlantPath(modelPath(obj)), {} };
      if (wmo)
      {
        auto* w = static_cast<WMOInstance*>(obj);
        bool anyIndoor = false;
        for (auto const& g : w->wmo->groups)
          anyIndoor = anyIndoor || g.is_indoor();
        if (anyIndoor)
        {
          auto const& ge = w->getGroupExtents();
          for (auto const& kv : ge)
            if (kv.first >= 0 && kv.first < int(w->wmo->groups.size()) && w->wmo->groups[size_t(kv.first)].is_indoor())
              c.indoor.push_back(kv.second);
        }
      }
      _candidates.push_back(std::move(c));
    };
    std::vector<SceneObject*> m2s, wmos;
    _world->getModelInstanceStorage().for_each_m2_instance([&](ModelInstance& mi) { m2s.push_back(&mi); });
    _world->getModelInstanceStorage().for_each_wmo_instance([&](WMOInstance& wi) { wmos.push_back(&wi); });
    for (auto* o : m2s)
      add(o, false);
    for (auto* o : wmos)
      add(o, true);
  }

  void SupportContext::gatherAround(SceneObject* obj, float margin)
  {
    auto const& e = obj->getExtents();
    gather(glm::vec2(e[0].x, e[0].z) - margin, glm::vec2(e[1].x, e[1].z) + margin);
  }

  std::optional<float> SupportContext::terrainHeight(float x, float z)
  {
    TileIndex const ti(glm::vec3(x, 0.f, z));
    if (!ti.is_valid() || !_world->mapIndex.tileLoaded(ti))
      return std::nullopt;
    MapTile* tile = _world->mapIndex.getTile(ti);
    if (!tile)
      return std::nullopt;
    int const cx = std::clamp(int(std::floor((x - tile->xbase) / CHUNKSIZE)), 0, 15);
    int const cz = std::clamp(int(std::floor((z - tile->zbase) / CHUNKSIZE)), 0, 15);
    MapChunk* c = tile->getChunk(unsigned(cx), unsigned(cz));
    if (!c)
      return std::nullopt;
    float const dx = x - c->xbase, dz = z - c->zbase;
    if (c->holes)
    {
      int const hx = std::clamp(int(std::floor(dx / MINICHUNKSIZE)), 0, 3);
      int const hz = std::clamp(int(std::floor(dz / MINICHUNKSIZE)), 0, 3);
      if (c->isHole(hx, hz))
        return std::nullopt;
    }
    int const i = std::clamp(int(std::floor(dx / UNITSIZE)), 0, 7);
    int const j = std::clamp(int(std::floor(dz / UNITSIZE)), 0, 7);
    glm::vec3 const& tl = c->mVertices[17 * j + i];
    glm::vec3 const& tr = c->mVertices[17 * j + i + 1];
    glm::vec3 const& bl = c->mVertices[17 * (j + 1) + i];
    glm::vec3 const& br = c->mVertices[17 * (j + 1) + i + 1];
    glm::vec3 const& cc = c->mVertices[17 * j + 9 + i];
    // The quad is a fan of four triangles around its inner vertex: pick the one that holds (x, z).
    glm::vec3 const* tris[4][3] = { { &cc, &tl, &tr }, { &cc, &tr, &br }, { &cc, &br, &bl }, { &cc, &bl, &tl } };
    float bestErr = std::numeric_limits<float>::max(), bestH = cc.y;
    for (auto const& t : tris)
    {
      glm::vec2 const a(t[0]->x, t[0]->z), b(t[1]->x, t[1]->z), q(t[2]->x, t[2]->z), p(x, z);
      float const den = (b.y - q.y) * (a.x - q.x) + (q.x - b.x) * (a.y - q.y);
      if (std::fabs(den) < 1e-9f)
        continue;
      float const w0 = ((b.y - q.y) * (p.x - q.x) + (q.x - b.x) * (p.y - q.y)) / den;
      float const w1 = ((q.y - a.y) * (p.x - q.x) + (a.x - q.x) * (p.y - q.y)) / den;
      float const w2 = 1.f - w0 - w1;
      float const err = std::max({ -w0, -w1, -w2, 0.f });
      if (err < bestErr)
      {
        bestErr = err;
        bestH = w0 * t[0]->y + w1 * t[1]->y + w2 * t[2]->y;
      }
    }
    return bestH;
  }

  std::optional<float> SupportContext::liquidHeight(float x, float z)
  {
    TileIndex const ti(glm::vec3(x, 0.f, z));
    if (!ti.is_valid() || !_world->mapIndex.tileLoaded(ti))
      return std::nullopt;
    MapTile* tile = _world->mapIndex.getTile(ti);
    if (!tile)
      return std::nullopt;
    int const cx = std::clamp(int(std::floor((x - tile->xbase) / CHUNKSIZE)), 0, 15);
    int const cz = std::clamp(int(std::floor((z - tile->zbase) / CHUNKSIZE)), 0, 15);
    MapChunk* c = tile->getChunk(unsigned(cx), unsigned(cz));
    if (!c)
      return std::nullopt;
    ChunkWater* water = c->liquid_chunk();
    if (!water)
      return std::nullopt;
    auto* layers = water->getLayers();
    if (!layers)
      return std::nullopt;
    float const fx = std::clamp((x - c->xbase) / UNITSIZE, 0.f, 7.999f);
    float const fz = std::clamp((z - c->zbase) / UNITSIZE, 0.f, 7.999f);
    int const i = int(fx), j = int(fz);
    float const u = fx - float(i), v = fz - float(j);
    std::optional<float> best;
    for (auto& layer : *layers)
    {
      if (!layer.hasSubchunk(i, j))
        continue;
      auto const& vt = layer.getVertices();
      float const h = (1.f - u) * (1.f - v) * vt[size_t(9 * j + i)].position.y + u * (1.f - v) * vt[size_t(9 * j + i + 1)].position.y
                    + (1.f - u) * v * vt[size_t(9 * (j + 1) + i)].position.y + u * v * vt[size_t(9 * (j + 1) + i + 1)].position.y;
      if (!best || h > *best)
        best = h;
    }
    return best;
  }

  std::optional<float> SupportContext::support(glm::vec3 const& p, SceneObject* self, int* source, bool terrainOnly)
  {
    std::optional<float> best;
    int src = SrcNone;
    auto offer = [&](float h, int s)
    {
      if (!best || h > *best)
      {
        best = h;
        src = s;
      }
    };
    float const top = p.y + WINDOW;

    bool edited = false;
    if (_layer)
    {
      glm::vec3 const w = Everwood::noggitToWow(p);
      auto const g = _layer->groundProbe(w.x, w.y, top, 500.f);
      if (g.edited)
      {
        edited = true;
        if (g.z)
          offer(*g.z, SrcVoxel);
      }
    }

    bool indoor = false;   // inside an indoor group that has a floor under p: that floor, not the terrain
    if (!terrainOnly)
    {
      math::ray const ray(glm::vec3(p.x, top, p.z), glm::vec3(0.f, -1.f, 0.f));
      for (auto const& c : _candidates)
      {
        if (c.obj == self || c.plant)
          continue;
        if (p.x < c.lo.x || p.x > c.hi.x || p.z < c.lo.z || p.z > c.hi.z || c.lo.y > top)
          continue;
        selection_result hits;
        if (c.wmo)
        {
          static_cast<WMOInstance*>(c.obj)->intersect(ray, &hits, true, true, false);
          // Inside an indoor group (caves, cellars, interiors) with a floor under the point: the terrain poking
          // through above or below that floor is not what the object stands on.
          bool floorBelow = false;
          for (auto const& h : hits)
            floorBelow = floorBelow || h.first >= 0.f;
          if (floorBelow)
            for (auto const& box : c.indoor)
              if (p.x >= box.first.x && p.x <= box.second.x && p.z >= box.first.z && p.z <= box.second.z
                  && p.y >= box.first.y - 0.5f && p.y <= box.second.y)
                indoor = true;
        }
        else
        {
          static_cast<ModelInstance*>(c.obj)->intersect(glm::mat4x4(1.f), ray, &hits, 0, false, false, false);
        }
        for (auto const& h : hits)
          if (h.first >= 0.f)
            offer(top - h.first, c.wmo ? SrcWmo : SrcM2);
      }
    }

    if (!edited && !indoor)
      if (auto const t = terrainHeight(p.x, p.z))
        offer(*t, SrcTerrain);

    // Liquid: lily pads, boats, docks and flotsam rest on the surface (only a surface at or below the window counts,
    // so things on the bottom of a lake still stand on the ground).
    if (!terrainOnly)
      if (auto const l = liquidHeight(p.x, p.z); l && *l <= top)
        offer(*l, SrcWater);

    if (source)
      *source = src;
    return best;
  }

  // -------------------------------------------------------------------------------------------- evaluation
  Evaluation evaluate(SupportContext& ctx, SceneObject* obj, Footprint const& fp, Settings const& s)
  {
    Evaluation e;
    if (!fp.valid || fp.samples.empty())
      return e;
    e.valid = true;
    e.samples = int(fp.samples.size());
    bool const plant = obj->which() == eMODEL && isPlantPath(modelPath(obj));
    float const hangThreshold = plant ? 2.f * s.tolerance : s.tolerance;
    e.minGap = std::numeric_limits<float>::max();
    e.maxGap = std::numeric_limits<float>::lowest();
    e.buried = std::numeric_limits<float>::max();
    int supported = 0;
    float bestTouch = std::numeric_limits<float>::max();
    for (auto const& p : fp.samples)
    {
      int src = SrcNone;
      // In water: a base point at the liquid surface or up to WATER_DEPTH under it floats (lily pads, boats, buoys,
      // flotsam, piers); deeper points stand on the bottom like anything else.
      if (auto const liq = ctx.liquidHeight(p.x, p.z); liq && p.y <= *liq + s.tolerance && p.y >= *liq - WATER_DEPTH)
      {
        ++supported;
        ++e.touching;
        e.minGap = std::min(e.minGap, 0.f);
        e.maxGap = std::max(e.maxGap, 0.f);
        e.buried = std::min(e.buried, 0.f);
        if (bestTouch > 0.f)
        {
          bestTouch = 0.f;
          e.restSource = SrcWater;
        }
        continue;
      }
      auto const sup = ctx.support(p, obj, &src);
      if (!sup)
      {
        // nothing at all below (an ADT hole with no WMO under it, e.g. a cellar door or cave mouth cut for this
        // very object): not counted either way, unless no sample has any support ("no ground")
        ++e.unsupported;
        continue;
      }
      ++supported;
      float const gap = p.y - *sup;
      e.minGap = std::min(e.minGap, gap);
      e.maxGap = std::max(e.maxGap, gap);
      e.buried = std::min(e.buried, -gap);
      if (gap <= s.tolerance)
      {
        ++e.touching;
        if (std::fabs(gap) < bestTouch)
        {
          bestTouch = std::fabs(gap);
          e.restSource = src;
        }
      }
      else if (gap > hangThreshold && fp.minY - *sup > hangThreshold)
      {
        ++e.hanging;
        e.maxHang = std::max(e.maxHang, gap);
      }
    }
    if (!supported)
    {
      e.noGround = true;
      e.minGap = e.maxGap = NO_GROUND;
    }
    e.fraction = supported ? float(e.hanging) / float(supported) : 0.f;
    return e;
  }

  std::vector<Finding> checkObject(SupportContext& ctx, SceneObject* obj, Settings const& s)
  {
    std::vector<Finding> out;
    if (!finished(obj) || obj->chunk_mover_preview)
      return out;
    bool const wmo = obj->which() == eWMO;
    if ((wmo && !s.includeWmo) || (!wmo && !s.includeM2))
      return out;
    if (isSkippedPath(modelPath(obj), s.skipPatterns))
      return out;
    Footprint const fp = footprint(obj);
    Evaluation const e = evaluate(ctx, obj, fp, s);
    if (!e.valid)
      return out;

    auto make = [&](Kind kind, float value, std::vector<FixKind> fixes, std::string detail)
    {
      Finding f;
      f.kind = kind;
      f.uid = obj->uid;
      f.model = modelPath(obj);
      f.wmo = wmo;
      TileIndex const t(obj->pos);
      f.tileX = int(t.x);
      f.tileZ = int(t.z);
      f.pos = obj->pos;
      f.value = value;
      f.fraction = e.fraction;
      f.fixes = std::move(fixes);
      f.detail = std::move(detail);
      out.push_back(std::move(f));
    };

    char buf[160];
    if (e.touching == 0)
    {
      if (s.checkFloating)
      {
        if (e.noGround)
          make(Kind::Floating, NO_GROUND, { FixKind::Rest }, "no ground below the base");
        else
        {
          std::snprintf(buf, sizeof buf, "hovers %.2f yd over its support (%d samples)", double(e.minGap), e.samples);
          make(Kind::Floating, e.minGap, { FixKind::Rest, FixKind::Align }, buf);
        }
      }
      return out;
    }

    if (s.checkPartly && e.samples - e.unsupported >= 3 && e.hanging > 0 && e.fraction >= s.partialFraction)
    {
      std::snprintf(buf, sizeof buf, "%.0f%% of the base hangs, largest gap %.2f yd", double(e.fraction * 100.f)
                    , double(std::min(e.maxHang, NO_GROUND)));
      make(Kind::PartlyFloating, std::min(e.maxHang, NO_GROUND), { FixKind::Settle, FixKind::Align }, buf);
    }

    if (s.checkBuried && !e.noGround && e.buried > s.buriedDepth)
    {
      std::snprintf(buf, sizeof buf, "sunk at least %.2f yd at every sample", double(e.buried));
      make(Kind::Buried, e.buried, { FixKind::Rest }, buf);
    }
    return out;
  }

  // ------------------------------------------------------------------------------------------------- fixes
  namespace
  {
    // Gaps of the samples that have support.
    std::vector<float> gaps(SupportContext& ctx, SceneObject* obj, Footprint const& fp, bool terrainOnly = false)
    {
      std::vector<float> g;
      for (auto const& p : fp.samples)
        if (auto const sup = ctx.support(p, obj, nullptr, terrainOnly))
          g.push_back(p.y - *sup);
      return g;
    }
  }

  bool restObject(SupportContext& ctx, SceneObject* obj, Settings const&, std::string* report)
  {
    Footprint const fp = footprint(obj);
    if (!fp.valid)
      return false;
    ctx.gatherAround(obj);
    auto const g = gaps(ctx, obj, fp);
    if (g.empty())
    {
      if (report)
        *report = "no ground below";
      return false;
    }
    float const minGap = *std::min_element(g.begin(), g.end());
    if (std::fabs(minGap) < 0.005f)
    {
      if (report)
        *report = "already resting";
      return false;
    }
    moveObject(ctx.world(), obj, obj->pos - glm::vec3(0.f, minGap, 0.f));
    if (report)
    {
      char buf[96];
      std::snprintf(buf, sizeof buf, "%s %.2f yd", minGap > 0.f ? "dropped" : "lifted", double(std::fabs(minGap)));
      *report = buf;
    }
    return true;
  }

  bool settleObject(SupportContext& ctx, SceneObject* obj, Settings const& s, std::string* report)
  {
    Footprint const fp = footprint(obj);
    if (!fp.valid)
      return false;
    ctx.gatherAround(obj);
    auto const g = gaps(ctx, obj, fp);
    if (g.empty())
      return false;
    float const maxGap = *std::max_element(g.begin(), g.end());
    float const minGap = *std::min_element(g.begin(), g.end());
    if (maxGap <= s.tolerance * 0.5f)
    {
      if (report)
        *report = "nothing hangs";
      return false;
    }
    float const drop = std::min(maxGap, 20.f);
    moveObject(ctx.world(), obj, obj->pos - glm::vec3(0.f, drop, 0.f));
    if (report)
    {
      char buf[128];
      std::snprintf(buf, sizeof buf, "settled %.2f yd, other side sinks %.2f yd%s", double(drop), double(drop - minGap)
                    , maxGap > 20.f ? " (capped at 20 yd)" : "");
      *report = buf;
    }
    return true;
  }

  float tiltDegrees(SceneObject* obj)
  {
    obj->ensureExtents();
    glm::vec3 const up = glm::normalize(glm::vec3(obj->transformMatrix() * glm::vec4(0.f, 1.f, 0.f, 0.f)));
    return std::acos(std::clamp(up.y, -1.f, 1.f)) * DEG;
  }

  bool alignObject(SupportContext& ctx, SceneObject* obj, Settings const& s, int upright, std::string* report)
  {
    Footprint fp = footprint(obj);
    if (!fp.valid)
      return false;
    ctx.gatherAround(obj, 4.f);
    bool const keep = upright < 0 ? keepUpright(modelPath(obj), s.uprightMode) : upright == 1;

    float tilt = 0.f;
    glm::vec3 axis(1.f, 0.f, 0.f);
    if (!keep)
    {
      // Least-squares plane h = a x + b z + c through the support under the footprint (a ring when it is tiny).
      std::vector<glm::vec3> pts;
      std::vector<glm::vec2> where;
      if (fp.diameter >= 1.5f && fp.samples.size() >= 3)
        for (auto const& p : fp.samples)
          where.emplace_back(p.x, p.z);
      else
      {
        float const r = std::max(1.5f, fp.diameter * 0.5f);
        for (int i = 0; i < 8; ++i)
          where.emplace_back(fp.center.x + r * std::cos(float(i) * 0.785398f), fp.center.y + r * std::sin(float(i) * 0.785398f));
      }
      for (auto const& w : where)
        if (auto const sup = ctx.support(glm::vec3(w.x, fp.minY + 50.f, w.y), obj, nullptr, false))
          pts.emplace_back(w.x - fp.center.x, *sup, w.y - fp.center.y);
      if (pts.size() >= 3)
      {
        double sxx = 0, sxz = 0, szz = 0, sx = 0, sz = 0, sh = 0, sxh = 0, szh = 0, n = double(pts.size());
        for (auto const& p : pts)
        {
          sxx += double(p.x) * p.x; sxz += double(p.x) * p.z; szz += double(p.z) * p.z;
          sx += p.x; sz += p.z; sh += p.y; sxh += double(p.x) * p.y; szh += double(p.z) * p.y;
        }
        // normal equations for [a b c]
        double const m[3][4] = { { sxx, sxz, sx, sxh }, { sxz, szz, sz, szh }, { sx, sz, n, sh } };
        double a[3][4];
        std::copy(&m[0][0], &m[0][0] + 12, &a[0][0]);
        bool ok = true;
        for (int c = 0; c < 3 && ok; ++c)
        {
          int piv = c;
          for (int r = c + 1; r < 3; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[piv][c]))
              piv = r;
          if (std::fabs(a[piv][c]) < 1e-9)
          {
            ok = false;
            break;
          }
          for (int k = 0; k < 4; ++k)
            std::swap(a[c][k], a[piv][k]);
          for (int r = 0; r < 3; ++r)
            if (r != c)
            {
              double const f = a[r][c] / a[c][c];
              for (int k = c; k < 4; ++k)
                a[r][k] -= f * a[c][k];
            }
        }
        if (ok)
        {
          float const pa = float(a[0][3] / a[0][0]), pb = float(a[1][3] / a[1][1]);
          glm::vec3 const n3 = glm::normalize(glm::vec3(-pa, 1.f, -pb));
          glm::vec3 const c = glm::cross(glm::vec3(0.f, 1.f, 0.f), n3);
          float const len = glm::length(c);
          if (len > 1e-5f)
          {
            axis = c / len;
            tilt = std::min(std::acos(std::clamp(n3.y, -1.f, 1.f)), s.maxTiltDeg / DEG);
          }
        }
      }
    }

    // New rotation: the tilt applied to the object's heading alone (an earlier tilt is replaced).
    World* world = ctx.world();
    NOGGIT_CUR_ACTION->registerObjectTransformed(obj);
    world->updateTilesEntry(obj, model_update::remove);
    glm::mat4x4 const base = glm::eulerAngleY(glm::radians(obj->dir.y - 90.f));
    glm::mat4x4 const r = tilt > 0.f ? glm::rotate(glm::mat4x4(1.f), tilt, axis) * base : base;
    float t1 = 0.f, t2 = 0.f, t3 = 0.f;
    glm::extractEulerAngleYZX(r, t1, t2, t3);
    obj->dir.y = t1 * DEG + 90.f;
    obj->dir.x = -t2 * DEG;
    obj->dir.z = t3 * DEG;
    obj->recalcExtents();
    world->updateTilesEntry(obj, model_update::add);

    // Then rest on the ground with the new base.
    std::string rest;
    restObject(ctx, obj, s, &rest);
    if (report)
    {
      char buf[160];
      std::snprintf(buf, sizeof buf, "%s %.1f deg, %s", keep ? "kept upright," : "tilted", double(tilt * DEG), rest.c_str());
      *report = buf;
    }
    return true;
  }

  bool applyFix(SupportContext& ctx, SceneObject* obj, FixKind fix, Settings const& s, std::string* report)
  {
    switch (fix)
    {
      case FixKind::Rest: return restObject(ctx, obj, s, report);
      case FixKind::Settle: return settleObject(ctx, obj, s, report);
      case FixKind::Align: return alignObject(ctx, obj, s, -1, report);
    }
    return false;
  }

  // ------------------------------------------------------------------------------------------ follow ground
  namespace
  {
    struct FollowEntry
    {
      bool follows = false;
      float gap0 = 0.f;
      std::vector<glm::vec3> rel;    // base samples relative to the object position
    };

    struct FollowState
    {
      Action* action = nullptr;
      std::unordered_map<std::uint32_t, FollowEntry> cache;
      int moves = 0;
      bool connected = false;
      std::map<void*, std::function<void(bool)>> listeners;
      int enabled = -1;              // -1 = not read from the settings yet
    };

    FollowState& follow()
    {
      static FollowState state;
      return state;
    }

    float terrainGap(SupportContext& ctx, SceneObject* obj, std::vector<glm::vec3> const& rel, bool& any)
    {
      float g = std::numeric_limits<float>::max();
      any = false;
      for (auto const& r : rel)
      {
        glm::vec3 const p = obj->pos + r;
        if (auto const sup = ctx.support(p, obj, nullptr, true))
        {
          g = std::min(g, p.y - *sup);
          any = true;
        }
      }
      return g;
    }
  }

  bool followGroundEnabled()
  {
    auto& st = follow();
    if (st.enabled < 0)
      st.enabled = QSettings().value("everwood/map_check/follow_ground", true).toBool() ? 1 : 0;
    return st.enabled == 1;
  }

  void setFollowGroundEnabled(bool on)
  {
    auto& st = follow();
    if (st.enabled == int(on))
      return;
    st.enabled = on ? 1 : 0;
    QSettings settings;
    settings.setValue("everwood/map_check/follow_ground", on);
    auto listeners = st.listeners;
    for (auto& kv : listeners)
      kv.second(on);
  }

  void addFollowGroundListener(void* owner, std::function<void(bool)> fn)
  {
    follow().listeners[owner] = std::move(fn);
  }

  void removeFollowGroundListener(void* owner)
  {
    follow().listeners.erase(owner);
  }

  int takeFollowMoves()
  {
    int const n = follow().moves;
    follow().moves = 0;
    return n;
  }

  void followGroundEdit(World* world, Everwood::EverwoodLayer* layer, glm::vec3 const& center, float radius
                        , bool m2, bool wmo, std::function<void()> const& edit)
  {
    Action* action = NOGGIT_CUR_ACTION;
    if (!world || !followGroundEnabled() || !action || (!m2 && !wmo))
    {
      edit();
      return;
    }
    auto& st = follow();
    if (!st.connected)
    {
      st.connected = true;
      QObject::connect(NOGGIT_ACTION_MGR, &Noggit::ActionManager::onActionEnd, [](Noggit::Action*)
      {
        follow().cache.clear();
        follow().action = nullptr;
      });
    }
    if (action != st.action)
    {
      st.cache.clear();
      st.action = action;
    }

    // The objects whose box reaches the brush.
    glm::vec2 const lo(center.x - radius, center.z - radius), hi(center.x + radius, center.z + radius);
    std::vector<SceneObject*> objs;
    auto take = [&](SceneObject* o)
    {
      if (o->chunk_mover_preview)
        return;
      auto const& e = o->getExtents();
      if (e[1].x < lo.x || e[0].x > hi.x || e[1].z < lo.y || e[0].z > hi.y)
        return;
      objs.push_back(o);
    };
    if (m2)
      world->getModelInstanceStorage().for_each_m2_instance([&](ModelInstance& mi) { take(&mi); });
    if (wmo)
      world->getModelInstanceStorage().for_each_wmo_instance([&](WMOInstance& wi) { take(&wi); });

    SupportContext ctx(world, layer);
    bool gathered = false;
    Settings const& s = globalSettings();
    for (auto* o : objs)
    {
      if (st.cache.count(o->uid))
        continue;
      FollowEntry entry;
      Footprint const fp = footprint(o);
      if (fp.valid)
      {
        if (!gathered)
        {
          ctx.gather(lo - 64.f, hi + 64.f);
          gathered = true;
        }
        // Resting = the base touches its support and that support is the ground (terrain / voxel), not a WMO
        // floor or another object.
        Evaluation const e = evaluate(ctx, o, fp, s);
        bool const onGround = e.restSource == SrcTerrain || e.restSource == SrcVoxel;
        if (e.valid && e.touching > 0 && onGround)
        {
          for (auto const& p : fp.samples)
            entry.rel.push_back(p - o->pos);
          bool any = false;
          entry.gap0 = terrainGap(ctx, o, entry.rel, any);
          entry.follows = any;
        }
      }
      st.cache.emplace(o->uid, std::move(entry));
    }

    edit();

    for (auto* o : objs)
    {
      auto it = st.cache.find(o->uid);
      if (it == st.cache.end() || !it->second.follows)
        continue;
      bool any = false;
      float const now = terrainGap(ctx, o, it->second.rel, any);
      if (!any)
        continue;
      float const delta = it->second.gap0 - now;
      if (std::fabs(delta) < 1e-3f)
        continue;
      moveObject(world, o, o->pos + glm::vec3(0.f, delta, 0.f));
      ++st.moves;
    }
  }

  // -------------------------------------------------------------------------------------------- ignore list
  void IgnoreList::load(std::string const& projectPath)
  {
    _entries.clear();
    _path = QDir(QString::fromStdString(projectPath)).absoluteFilePath("everwood/mapcheck_ignore.json").toStdString();
    QFile file(QString::fromStdString(_path));
    if (!file.open(QIODevice::ReadOnly))
      return;
    QJsonDocument const doc = QJsonDocument::fromJson(file.readAll());
    for (auto const& v : doc.object().value("ignored").toArray())
    {
      QJsonObject const o = v.toObject();
      _entries.push_back({ o.value("map").toInt(), std::uint32_t(o.value("uid").toDouble()), o.value("model").toString().toStdString()
                         , o.value("kind").toString().toStdString() });
    }
  }

  bool IgnoreList::save() const
  {
    if (_path.empty())
      return false;
    QJsonArray arr;
    for (auto const& e : _entries)
    {
      QJsonObject o;
      o.insert("map", e.map);
      o.insert("uid", double(e.uid));
      o.insert("model", QString::fromStdString(e.model));
      o.insert("kind", QString::fromStdString(e.kind));
      arr.append(o);
    }
    QJsonObject root;
    root.insert("version", 1);
    root.insert("ignored", arr);
    QFileInfo const info(QString::fromStdString(_path));
    QDir().mkpath(info.absolutePath());
    QFile file(QString::fromStdString(_path));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
  }

  bool IgnoreList::contains(int mapId, std::uint32_t uid, std::string const& model, std::string const& kind) const
  {
    std::string const m = lower(model);
    for (auto const& e : _entries)
      if (e.map == mapId && e.uid == uid && lower(e.model) == m && (e.kind.empty() || e.kind == kind))
        return true;
    return false;
  }

  void IgnoreList::add(int mapId, std::uint32_t uid, std::string const& model, std::string const& kind)
  {
    if (!contains(mapId, uid, model, kind))
      _entries.push_back({ mapId, uid, model, kind });
  }

  void IgnoreList::remove(int mapId, std::uint32_t uid, std::string const& model, std::string const& kind)
  {
    std::string const m = lower(model);
    _entries.erase(std::remove_if(_entries.begin(), _entries.end(), [&](Entry const& e)
    {
      return e.map == mapId && e.uid == uid && lower(e.model) == m && (e.kind.empty() || e.kind == kind);
    }), _entries.end());
  }
}
