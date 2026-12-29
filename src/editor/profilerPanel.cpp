// The editor's Profiler panel: a graph of the last frames' CPU and GPU times and a table of the stages of the frame,
// and the table of what takes the video memory.

#include "editor/profilerPanel.h"

#include "engine/engine.h"
#include <algorithm>
#include <imgui/imgui.h>

namespace {
const ImU32 kCpuColor = IM_COL32(255, 170, 60, 255);
const ImU32 kGpuColor = IM_COL32(90, 200, 255, 255);

void drawGraph(const std::vector<ProfileFrame> &frames, float height) {
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float width = std::max(ImGui::GetContentRegionAvail().x, 50.0f);
  ImGui::InvisibleButton("##profileGraph", ImVec2(width, height));
  ImDrawList *draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(20, 20, 20, 200));

  // A scale that holds still while the numbers wobble: the next step up of 2, 4, 8, 16, 33 ms over the worst frame
  float worst = 1.0f;
  for (const ProfileFrame &frame : frames)
    worst = std::max({worst, frame.cpu, frame.gpu});
  float scale = 2.0f;
  while (scale < worst && scale < 1000.0f)
    scale *= 2.0f;

  if (frames.size() >= 2) {
    const float step = width / static_cast<float>(Profiler::kHistory - 1);
    // The newest frame at the right edge; the line grows from the right while the history fills
    const float left = origin.x + width - step * static_cast<float>(frames.size() - 1);
    auto line = [&](ImU32 color, auto value) {
      ImVec2 previous(0.0f, 0.0f);
      bool havePrevious = false;
      for (size_t i = 0; i < frames.size(); ++i) {
        const float v = value(frames[i]);
        if (v < 0.0f) {
          havePrevious = false;
          continue;
        }
        const ImVec2 point(left + step * static_cast<float>(i),
                           origin.y + height - std::min(v / scale, 1.0f) * (height - 2.0f) - 1.0f);
        if (havePrevious)
          draw->AddLine(previous, point, color, 1.5f);
        previous = point;
        havePrevious = true;
      }
    };
    line(kGpuColor, [](const ProfileFrame &f) { return f.gpu; });
    line(kCpuColor, [](const ProfileFrame &f) { return f.cpu; });
  }
  // Reference lines at 60 and 30 frames a second, when the scale shows them
  for (float ms : {16.67f, 33.33f}) {
    if (ms > scale)
      continue;
    const float y = origin.y + height - ms / scale * (height - 2.0f) - 1.0f;
    draw->AddLine(ImVec2(origin.x, y), ImVec2(origin.x + width, y), IM_COL32(255, 255, 255, 40));
  }
  char label[32];
  std::snprintf(label, sizeof label, "%g ms", scale);
  draw->AddText(ImVec2(origin.x + 4.0f, origin.y + 2.0f), IM_COL32(200, 200, 200, 255), label);
  if (ImGui::IsItemHovered() && !frames.empty()) {
    const float step = width / static_cast<float>(Profiler::kHistory - 1);
    const int back = static_cast<int>((origin.x + width - ImGui::GetMousePos().x) / step + 0.5f);
    const int index = static_cast<int>(frames.size()) - 1 - back;
    if (index >= 0 && index < static_cast<int>(frames.size())) {
      const ProfileFrame &frame = frames[static_cast<size_t>(index)];
      if (frame.gpu >= 0.0f)
        ImGui::SetTooltip("%d frames ago\ncpu %.2f ms\ngpu %.2f ms", back, frame.cpu, frame.gpu);
      else
        ImGui::SetTooltip("%d frames ago\ncpu %.2f ms\ngpu n/a", back, frame.cpu);
    }
  }
}
} // namespace

void ProfilerPanel::draw(Engine &engine, float uiScale) {
  bool open = true;
  // Opened from the menu or Settings: it comes to the front of the tab it sits in (the window exists after its first
  // Begin, even as a hidden tab)
  // The first frames after it opens: the dock settles its tabs over the first one
  if (!m_wasOpen)
    m_focusFrames = 4;
  const bool justOpened = m_focusFrames > 0;
  if (justOpened)
    --m_focusFrames;
  m_wasOpen = true;
  if (!ImGui::Begin("Profiler", &open)) {
    ImGui::End();
    if (justOpened)
      ImGui::SetWindowFocus("Profiler");
    if (!open)
      engine.setToggle(Toggle::ShowProfiler, false);
    return;
  }
  if (!open)
    engine.setToggle(Toggle::ShowProfiler, false);
  if (justOpened)
    ImGui::SetWindowFocus();

  ImGui::Checkbox("Freeze", &m_frozen);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Keeps what is shown, to read a spike; the game goes on");
  if (!m_frozen) {
    m_rows = engine.profile();
    m_frames = Profiler::global().history();
  }
  if (ImGui::BeginTabBar("##views")) {
    if (ImGui::BeginTabItem("Time")) {
      drawTime(uiScale);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Memory")) {
      drawMemory(engine, uiScale);
      ImGui::EndTabItem();
    } else {
      m_memoryAt = -1.0; // read again when it is back, even frozen: what it had is old
    }
    ImGui::EndTabBar();
  }
  ImGui::End();
}

void ProfilerPanel::drawTime(float uiScale) {
  bool gpuTiming = Profiler::global().gpuTiming();
  if (ImGui::Checkbox("GPU timers", &gpuTiming))
    Profiler::global().setGpuTiming(gpuTiming);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip(
        "Off times the CPU only. The queries cost time of their own on some drivers (about 0.8 ms a frame\n"
        "on macOS), so turn them off to see what the frame costs without them.");
  ImGui::SameLine();
  ImGui::TextColored(ImColor(kCpuColor).Value, "CPU work");
  ImGui::SameLine();
  if (Profiler::global().gpuSupported() && gpuTiming)
    ImGui::TextColored(ImColor(kGpuColor).Value, "GPU (render)");
  else
    ImGui::TextDisabled(gpuTiming ? "GPU: n/a (no timer queries)" : "GPU: off");

  drawGraph(m_frames, 90.0f * uiScale);

  const ProfileEntry *frame = Profiler::find(m_rows, "frame");
  const ProfileEntry *swap = Profiler::find(m_rows, "swap");
  const double work = frame ? std::max(frame->cpuMs - (swap ? swap->cpuMs : 0.0), 1e-6) : 1.0;
  if (ImGui::BeginTable("##stages", 6,
                        ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_SizingFixedFit)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Stage", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("CPU ms");
    ImGui::TableSetupColumn("CPU max");
    ImGui::TableSetupColumn("GPU ms");
    ImGui::TableSetupColumn("GPU max");
    ImGui::TableSetupColumn("% work");
    ImGui::TableHeadersRow();
    for (const ProfileEntry &row : m_rows) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::Indent(12.0f * uiScale * static_cast<float>(row.depth));
      ImGui::TextUnformatted(row.name.c_str());
      ImGui::Unindent(12.0f * uiScale * static_cast<float>(row.depth));
      ImGui::TableNextColumn();
      ImGui::Text("%.3f", row.cpuMs);
      ImGui::TableNextColumn();
      ImGui::Text("%.3f", row.cpuMax);
      ImGui::TableNextColumn();
      if (row.hasGpu())
        ImGui::Text("%.3f", row.gpuMs);
      else
        ImGui::TextDisabled("-");
      ImGui::TableNextColumn();
      if (row.hasGpu())
        ImGui::Text("%.3f", row.gpuMax);
      else
        ImGui::TextDisabled("-");
      ImGui::TableNextColumn();
      if (row.name == "swap")
        ImGui::TextDisabled("(waits)");
      else if (row.depth == 0)
        ImGui::TextDisabled("-");
      else
        ImGui::Text("%.0f%%", row.cpuMs / work * 100.0);
    }
    ImGui::EndTable();
  }
}

void ProfilerPanel::drawMemory(Engine &engine, float uiScale) {
  constexpr double kEvery = 0.5; // seconds: reading it looks at every texture and buffer
  const double now = ImGui::GetTime();
  if (m_memoryAt < 0.0 || (!m_frozen && now - m_memoryAt >= kEvery)) {
    m_memory = engine.videoMemory();
    m_memoryAt = now;
  }

  uint64_t listed = 0;
  for (const VideoMemoryGroup &group : m_memory.groups)
    listed += group.bytes;
  const auto megabytes = [](uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
  char text[96];
  std::snprintf(text, sizeof text, "%.0f of %.0f MB", megabytes(m_memory.used), megabytes(m_memory.budget));
  const float share =
      m_memory.budget > 0
          ? static_cast<float>(static_cast<double>(m_memory.used) / static_cast<double>(m_memory.budget))
          : 0.0f;
  ImGui::ProgressBar(std::min(share, 1.0f), ImVec2(-1.0f, 0.0f), text);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("What the whole program uses, of what the system lets it use before the game slows down or runs\n"
                      "out of memory. The limit changes with the other programs that are open.");
  const uint64_t accounted = listed + m_memory.reserved;
  ImGui::TextDisabled("Listed below %.0f MB, reserved but empty %.0f MB, driver and window %.0f MB", megabytes(listed),
                      megabytes(m_memory.reserved),
                      megabytes(m_memory.used > accounted ? m_memory.used - accounted : 0));
  if (m_memory.outside > 0)
    ImGui::TextDisabled("In the computer's own memory: %.0f MB", megabytes(m_memory.outside));

  if (!ImGui::BeginTable("##memory", 4,
                         ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                             ImGuiTableFlags_SizingFixedFit))
    return;
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("MB", 0, 70.0f * uiScale);
  ImGui::TableSetupColumn("Count", 0, 60.0f * uiScale);
  ImGui::TableSetupColumn("% listed", 0, 60.0f * uiScale);
  ImGui::TableHeadersRow();
  const auto numbers = [&](uint64_t bytes, int count) {
    ImGui::TableNextColumn();
    ImGui::Text("%.1f", megabytes(bytes));
    ImGui::TableNextColumn();
    ImGui::Text("%d", count);
    ImGui::TableNextColumn();
    ImGui::Text("%.1f%%", static_cast<double>(bytes) / static_cast<double>(std::max<uint64_t>(listed, 1)) * 100.0);
  };
  for (const VideoMemoryGroup &group : m_memory.groups) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    const bool open = ImGui::TreeNodeEx(group.name.c_str(), ImGuiTreeNodeFlags_SpanAllColumns);
    numbers(group.bytes, group.count);
    if (!open)
      continue;
    for (const VideoMemoryItem &item : group.items) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      const size_t slash = item.name.find_last_of('/');
      ImGui::TextUnformatted(item.name.c_str() + (slash == std::string::npos ? 0 : slash + 1));
      if (slash != std::string::npos && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", item.name.c_str());
      numbers(item.bytes, item.count);
    }
    ImGui::TreePop();
  }
  ImGui::EndTable();
}
