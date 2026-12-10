// This file is part of Noggit3, licensed under GNU General Public License (version 3).
#include <noggit/mods/ModOverlay.hpp>
#include <noggit/mods/ModManager.hpp>
#include <noggit/MapView.h>
#include <math/sphere.hpp>

#include <external/qtimgui/imgui/imgui.h>
#include <external/imguizmo/ImGuizmo.h>
#include <external/glm/gtc/constants.hpp>
#include <external/glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>

namespace Noggit::Mods
{
  namespace
  {
    constexpr int MOD_OVERLAY_GIZMO_ID = 77;

    std::uint32_t packColor(glm::vec4 const& c)
    {
      auto byte = [](float v) -> std::uint32_t
      {
        return static_cast<std::uint32_t>(std::clamp(std::lround(v * 255.f), 0l, 255l));
      };
      return (byte(c.r) << 24) | (byte(c.g) << 16) | (byte(c.b) << 8) | byte(c.a);
    }

    struct ColorBatch
    {
      glm::vec4 color{1.f};
      std::vector<glm::vec3> segments;
    };

    void addSegment(std::map<std::uint32_t, ColorBatch>& batches, glm::vec4 const& color, glm::vec3 const& a, glm::vec3 const& b)
    {
      std::uint32_t key = packColor(color);
      auto& batch = batches[key];
      if (batch.segments.empty())
        batch.color = color;
      batch.segments.push_back(a);
      batch.segments.push_back(b);
    }

    float normalizeYaw(float rad)
    {
      float const two_pi = glm::two_pi<float>();
      float out = std::fmod(rad, two_pi);
      if (out < 0.f)
        out += two_pi;
      return out;
    }
  }

  void ModOverlayRenderer::draw(std::vector<Mod*> const& mods, glm::mat4 const& model_view, glm::mat4 const& projection, Noggit::NoggitRenderContext context)
  {
    glm::mat4 const mvp = projection * model_view;
    std::map<std::uint32_t, ColorBatch> batches;

    for (Mod* mod : mods)
    {
      if (!mod || !mod->overlay)
        continue;

      for (auto const& p : mod->overlay->paths)
      {
        if (p.points.size() < 2)
          continue;
        for (std::size_t i = 0; i + 1 < p.points.size(); ++i)
          addSegment(batches, p.color, p.points[i], p.points[i + 1]);
        if (p.closed && p.points.size() >= 3)
          addSegment(batches, p.color, p.points.back(), p.points.front());
      }

      for (auto const& m : mod->overlay->markers)
      {
        if (m.shape == "box")
        {
          glm::mat4 tf = glm::translate(glm::mat4(1.f), m.pos);
          tf = glm::rotate(tf, m.o, glm::vec3(0.f, 1.f, 0.f));
          glm::vec4 const col = m.selected ? glm::vec4(1.f, 0.95f, 0.25f, 1.f) : m.color;
          Noggit::Rendering::Primitives::WireBox::getInstance(context).draw(
            model_view, projection, tf, col, -m.half_extents, m.half_extents);
        }
        else
        {
          float const rad = std::clamp(m.radius, 0.15f, 20.f);
          _sphere.draw(mvp, m.pos, m.color, rad, 14, 10, std::clamp(m.color.a, 0.15f, 1.f), false, m.selected);
        }

        if (m.arrow)
        {
          glm::vec3 const fwd(-std::sin(m.o), 0.f, -std::cos(m.o));
          glm::vec3 const right(-fwd.z, 0.f, fwd.x);
          float const len = std::max(1.0f, m.radius * 2.0f);
          glm::vec3 const base = m.pos + glm::vec3(0.f, 0.25f, 0.f);
          glm::vec3 const tip = base + fwd * len;
          glm::vec4 const arrow_col = m.selected ? glm::vec4(1.f, 1.f, 0.4f, 1.f) : m.color;
          addSegment(batches, arrow_col, base, tip);
          addSegment(batches, arrow_col, tip, tip - fwd * 0.30f + right * 0.18f);
          addSegment(batches, arrow_col, tip, tip - fwd * 0.30f - right * 0.18f);
        }
      }
    }

    for (auto const& [key, batch] : batches)
    {
      (void)key;
      if (batch.segments.size() >= 2)
        _line.drawSegments(mvp, batch.segments, batch.color);
    }
  }

  bool ModOverlayRenderer::hasGizmo(std::vector<Mod*> const& mods) const
  {
    for (Mod* mod : mods)
    {
      if (!mod || !mod->overlay)
        continue;
      for (auto const& m : mod->overlay->markers)
      {
        if (m.gizmo)
          return true;
      }
    }
    return false;
  }

  bool ModOverlayRenderer::hasPickable(std::vector<Mod*> const& mods) const
  {
    for (Mod* mod : mods)
    {
      if (mod && mod->overlay && (!mod->overlay->markers.empty() || mod->overlay->pick_terrain))
        return true;
    }
    return false;
  }

  bool ModOverlayRenderer::pickMarker(math::ray const& ray, std::vector<Mod*> const& mods, Mod*& out_mod, OverlayMarker& out_marker) const
  {
    float best_t = std::numeric_limits<float>::max();
    bool found = false;

    for (Mod* mod : mods)
    {
      if (!mod || !mod->overlay)
        continue;
      for (auto const& m : mod->overlay->markers)
      {
        float const pick_radius = std::max(0.6f, m.shape == "box" ? glm::length(m.half_extents) : m.radius * 1.25f);
        math::sphere s{ m.pos, pick_radius };
        math::hit_result hit = ray.intersects_sphere(s);
        if (hit.hit && hit.t > 0.f && hit.t < best_t)
        {
          best_t = hit.t;
          out_mod = mod;
          out_marker = m;
          found = true;
        }
      }
    }
    return found;
  }

  void ModOverlayRenderer::renderImGuizmo(MapView* view, std::vector<Mod*> const& mods, glm::mat4 const& model_view, glm::mat4 const& projection
    , bool begin_frame_needed, std::function<void(Mod*, OverlayMarker const&, glm::vec3 const&, float)> const& on_transform)
  {
    (void)view;
    Mod* target_mod = nullptr;
    OverlayMarker* target_marker = nullptr;

    for (Mod* mod : mods)
    {
      if (!mod || !mod->overlay)
        continue;
      for (auto& m : mod->overlay->markers)
      {
        if (m.gizmo)
        {
          target_mod = mod;
          target_marker = &m;
          break;
        }
      }
      if (target_marker)
        break;
    }
    // A drag ended (or its marker went away): report ONE transform with the final position. Reporting every frame
    // would run the mod's Lua (file writes, overlay rebuilds) dozens of times a second while dragging.
    auto finish_drag = [&]
    {
      if (!_drag_active)
        return;
      _drag_active = false;
      Mod* const mod = _drag_mod;
      OverlayMarker done;
      done.id = _drag_id;
      done.layer = _drag_layer;
      done.pos = _drag_pos;
      done.o = _drag_o;
      _drag_mod = nullptr;
      if (on_transform && mod)
        on_transform(mod, done, done.pos, done.o);
    };

    _gizmo_screen.valid = false;
    if (!target_mod || !target_marker)
    {
      finish_drag();
      return;
    }
    if (_drag_active && (target_mod != _drag_mod || target_marker->id != _drag_id))
      finish_drag();

    glm::mat4 mv = model_view;
    glm::mat4 proj = projection;

    ImGuizmo::SetID(MOD_OVERLAY_GIZMO_ID);
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetScaleGizmoAxisLock(true);
    if (begin_frame_needed)
      ImGuizmo::BeginFrame();
    // Draw on the full-screen foreground list. SetDrawlist() alone takes the CURRENT window's list - MapView's
    // off-screen "Gizmo" host window at (-100,-100) - whose clip rect hid the arrows (they still took clicks).
    ImGuizmo::SetDrawlist(ImGui::GetForegroundDrawList());
    _gizmo_screen.begin_frame = begin_frame_needed;

    ImGuiIO& io = ImGui::GetIO();
    ImGuizmo::SetRect(0, 0, io.DisplaySize.x, io.DisplaySize.y);

    {
      auto to_screen = [&](glm::vec3 const& p, glm::vec2& out) -> bool
      {
        glm::vec4 const c = proj * mv * glm::vec4(p, 1.f);
        if (c.w <= 1e-4f)
          return false;
        out = glm::vec2((c.x / c.w * 0.5f + 0.5f) * io.DisplaySize.x, (0.5f - c.y / c.w * 0.5f) * io.DisplaySize.y);
        return true;
      };
      glm::vec2 center;
      if (to_screen(target_marker->pos, center))
      {
        _gizmo_screen.valid = true;
        _gizmo_screen.center = center;
        _gizmo_screen.display = glm::vec2(io.DisplaySize.x, io.DisplaySize.y);
        for (int i = 0; i < 3; ++i)
        {
          glm::vec3 axis(0.f);
          axis[i] = 1.f;
          glm::vec2 tip;
          _gizmo_screen.axis_dir[i] = glm::vec2(0.f);
          if (to_screen(target_marker->pos + axis, tip) && glm::length(tip - center) > 1e-4f)
            _gizmo_screen.axis_dir[i] = glm::normalize(tip - center);
        }
      }
    }

    glm::mat4 obj = glm::translate(glm::mat4(1.f), target_marker->pos);
    obj = glm::rotate(obj, target_marker->o, glm::vec3(0.f, 1.f, 0.f));
    glm::mat4 delta(1.f);

    ImGuizmo::OPERATION const op =
      (target_mod->overlay->gizmo_mode == "rotate") ? ImGuizmo::ROTATE : ImGuizmo::TRANSLATE;

    ImDrawList* const fg = ImGui::GetForegroundDrawList();
    int const vtx_before = fg->VtxBuffer.Size;
    bool const changed = ImGuizmo::Manipulate(&mv[0][0], &proj[0][0], op, ImGuizmo::WORLD, &obj[0][0], &delta[0][0], nullptr);
    _gizmo_screen.vtx_added = fg->VtxBuffer.Size - vtx_before;
    _gizmo_screen.mouse = glm::vec2(io.MousePos.x, io.MousePos.y);
    _gizmo_screen.mouse_down = io.MouseDown[0];
    _gizmo_screen.over = ImGuizmo::IsOver();
    _gizmo_screen.using_ = ImGuizmo::IsUsing();
    ++_gizmo_screen.frames;
    if (!ImGuizmo::IsUsing())
    {
      finish_drag();
      return;
    }
    if (!changed)
      return;

    glm::vec3 new_pos(obj[3]);
    float new_o = target_marker->o;
    if (op == ImGuizmo::ROTATE)
    {
      // Yaw only: the forward axis projected on the ground plane (a tilt from the free rotate ring is dropped,
      // the matrix is rebuilt from pos + yaw every frame). Translate keeps the yaw.
      glm::vec3 const z_axis(obj[2]);
      if (std::abs(z_axis.x) + std::abs(z_axis.z) > 1e-5f)
        new_o = normalizeYaw(std::atan2(z_axis.x, z_axis.z));
      new_pos = target_marker->pos;
    }

    target_marker->pos = new_pos;
    target_marker->o = new_o;
    _drag_active = true;
    _drag_mod = target_mod;
    _drag_id = target_marker->id;
    _drag_layer = target_marker->layer;
    _drag_pos = new_pos;
    _drag_o = new_o;
  }

  void ModOverlayRenderer::forgetMod(Mod* mod)
  {
    if (_drag_mod == mod)
    {
      _drag_active = false;
      _drag_mod = nullptr;
    }
  }

  void ModOverlayRenderer::unloadGL()
  {
    _sphere.unload();
    _line.unload();
  }
}
