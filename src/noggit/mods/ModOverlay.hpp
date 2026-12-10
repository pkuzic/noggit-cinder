// This file is part of Noggit3, licensed under GNU General Public License (version 3).
// 3D viewport marker/path overlay and ImGuizmo manipulation for Noggit Mods (API >= 4).
#pragma once

#include <math/ray.hpp>
#include <noggit/ContextObject.hpp>
#include <noggit/rendering/Primitives.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <functional>
#include <string>
#include <vector>

class MapView;

namespace Noggit::Mods
{
  struct Mod;

  struct OverlayMarker
  {
    std::string id;
    std::string layer;
    std::string shape = "sphere"; // "sphere" | "box"
    glm::vec3 pos{0.f};
    float o = 0.f;                // MaNGOS orientation in radians (Noggit fwd = (-sin(o), 0, -cos(o)))
    float radius = 0.55f;
    glm::vec3 half_extents{0.55f, 0.55f, 0.55f};
    glm::vec4 color{0.2f, 0.8f, 1.f, 0.9f};
    bool selected = false;
    bool gizmo = false;
    bool arrow = true;
  };

  struct OverlayPath
  {
    std::string id;
    std::string layer;
    std::vector<glm::vec3> points;
    glm::vec4 color{1.f, 0.85f, 0.2f, 0.95f};
    bool closed = false;
  };

  struct ModOverlayState
  {
    std::vector<OverlayMarker> markers;
    std::vector<OverlayPath> paths;
    std::string gizmo_mode = "translate"; // "translate" | "rotate"
    bool pick_terrain = false;
  };

  class ModOverlayRenderer
  {
  public:
    void draw(std::vector<Mod*> const& mods, glm::mat4 const& model_view, glm::mat4 const& projection, Noggit::NoggitRenderContext context);
    bool hasGizmo(std::vector<Mod*> const& mods) const;
    bool hasPickable(std::vector<Mod*> const& mods) const;
    bool pickMarker(math::ray const& ray, std::vector<Mod*> const& mods, Mod*& out_mod, OverlayMarker& out_marker) const;
    void renderImGuizmo(MapView* view, std::vector<Mod*> const& mods, glm::mat4 const& model_view, glm::mat4 const& projection
      , bool begin_frame_needed, std::function<void(Mod*, OverlayMarker const&, glm::vec3 const&, float)> const& on_transform);
    void unloadGL();
    // The mod stopped / reloaded: drop a pending drag that points at it.
    void forgetMod(Mod* mod);

    // Where the gizmo was drawn last frame, in ImGui display pixels (the map view's widget coordinates):
    // its centre and the screen direction of each world axis (X, Y up, Z). Read by the smoke harness to drag it.
    struct GizmoScreen
    {
      bool valid = false;
      glm::vec2 center{0.f};
      glm::vec2 axis_dir[3];
      glm::vec2 display{0.f};
      glm::vec2 mouse{0.f};
      bool mouse_down = false;
      bool over = false;
      bool using_ = false;
      unsigned frames = 0;
      int vtx_added = 0;   // vertices the last Manipulate drew (0 = nothing visible)
      bool begin_frame = false;
    };
    GizmoScreen const& gizmoScreen() const { return _gizmo_screen; }

  private:
    GizmoScreen _gizmo_screen;
    Noggit::Rendering::Primitives::Sphere _sphere;
    Noggit::Rendering::Primitives::Line _line;

    // The gizmo drag in progress: reported once, when the mouse lets go.
    bool _drag_active = false;
    Mod* _drag_mod = nullptr;
    std::string _drag_id;
    std::string _drag_layer;
    glm::vec3 _drag_pos{0.f};
    float _drag_o = 0.f;
  };
}
