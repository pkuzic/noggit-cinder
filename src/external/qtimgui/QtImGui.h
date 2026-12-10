#pragma once

#include <imgui.h>

class QWidget;
class QWindow;

namespace QtImGui {

#ifdef QT_WIDGETS_LIB
ImGuiContext* initialize(QWidget *window);
#endif

ImGuiContext* initialize(QWindow *window);
void newFrame();
// Test hook: ImGui reads this widget-local mouse position instead of the OS cursor while on (smoke harness only).
void setTestMousePos(bool on, int x, int y);

}
