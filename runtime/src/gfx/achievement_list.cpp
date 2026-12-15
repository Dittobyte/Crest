// SPDX-License-Identifier: GPL-3.0-or-later
// The achievement list with progress, for a game's menu (declared in nxrt/overlay.h). Everything shown comes from the installed rules file
// and the player's progress (nxrt/achievements.h): nothing here knows a game.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include <imgui.h>

#include "nxrt/achievements.h"
#include "nxrt/menu_i18n.h"
#include "nxrt/overlay.h"

namespace nxrt::gfx {
namespace {

constexpr ImU32 kDone = IM_COL32(140, 219, 140, 255);
constexpr ImU32 kBar = IM_COL32(107, 199, 245, 255);

enum Show { kShowAll, kShowOpen, kShowDone, kShowCount };
constexpr const char* kShowNames[kShowCount] = {"All", "Open", "Done"};

bool started(const ach::TrackerEntry& e) { return e.best > 0 || e.done; }

std::string upper_first(std::string s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 'a' + 'A');
    return s;
}

std::string second_line(const ach::TrackerEntry& e) {
    char text[96];
    if (!e.record) return e.hidden && !e.done ? tr("Hidden until it is unlocked") : e.desc;
    if (e.done) std::snprintf(text, sizeof text, tr("All %u tiers done"), e.tiers);
    else std::snprintf(text, sizeof text, tr("Tier %u of %u"), e.tiers_done + 1, e.tiers);
    std::string line = e.tiers > 1 ? text : "";
    if (e.best > e.current) {
        std::snprintf(text, sizeof text, tr("best %llu"), static_cast<unsigned long long>(e.best));
        line += (line.empty() ? "" : "   ") + std::string(text);
    }
    return line;
}

void clipped_text(ImDrawList* draw, ImVec2 at, float right, ImU32 color, const std::string& text) {
    draw->PushClipRect(at, ImVec2(right, at.y + ImGui::GetTextLineHeight() * 1.2f), true);
    draw->AddText(at, color, text.c_str());
    draw->PopClipRect();
}

// One entry: title and description on the left, the count and its bar on the right. The whole row takes the cursor.
void draw_row(const ach::TrackerEntry& e, const std::function<void(const std::string&)>& item) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float line = ImGui::GetTextLineHeight(), gap = style.ItemInnerSpacing.y;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = line * 2 + gap * 3;
    const std::string second = second_line(e);
    ImGui::PushID(e.id.c_str());
    ImVec4 under = ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered);
    under.w *= 0.3f;   // the cursor lies under the text and the bar: keep both readable
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, under);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, under);
    ImGui::Selectable("##row", false, ImGuiSelectableFlags_None, ImVec2(width, height));
    ImGui::PopStyleColor(2);
    const bool at_cursor = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    item(second.empty() ? e.title : e.title + ": " + second);
    ImGui::PopID();
    if (!ImGui::IsItemVisible()) return;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float left = at.x + style.FramePadding.x, right = at.x + width - style.FramePadding.x;
    const float column = right - width * 0.28f, top = at.y + gap, below = top + line + gap;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    clipped_text(draw, ImVec2(left, top), column - style.ItemSpacing.x, e.done ? kDone : text, e.title);
    clipped_text(draw, ImVec2(left, below), column - style.ItemSpacing.x, at_cursor ? text : dim, second);

    char count[64];
    const bool counts = e.target > 0 && !(e.done && !e.record);   // an unlocked achievement stays unlocked, whatever this save says
    if (counts)
        std::snprintf(count, sizeof count, "%llu / %llu", static_cast<unsigned long long>(std::min(e.current, e.target)),
                      static_cast<unsigned long long>(e.target));
    else std::snprintf(count, sizeof count, "%s", e.done ? tr("Done") : tr("Open"));
    draw->AddText(ImVec2(right - ImGui::CalcTextSize(count).x, top), e.done ? kDone : counts ? text : dim, count);
    if (!counts) return;
    const float thick = line * 0.4f, bar = below + (line - thick) * 0.5f;
    const float part = e.done ? 1.f : static_cast<float>(std::min(1.0, static_cast<double>(e.current) / static_cast<double>(e.target)));
    draw->AddRectFilled(ImVec2(column, bar), ImVec2(right, bar + thick), ImGui::GetColorU32(ImGuiCol_FrameBg), thick * 0.5f);
    if (part > 0.f)
        draw->AddRectFilled(ImVec2(column, bar), ImVec2(column + std::max(thick, (right - column) * part), bar + thick), e.done ? kDone : kBar,
                            thick * 0.5f);
}

}  // namespace

void draw_achievement_list(const std::function<void(const std::string& help)>& item) {
    static bool records = false;   // the list shown; kept while the game runs
    static int show = kShowAll;
    const auto list = ach::tracker();
    if (!list) {
        ImGui::TextDisabled("%s", tr("No achievement list is installed."));
        return;
    }

    unsigned total[2] = {}, done[2] = {}, unseen = 0;   // achievements; record tiers; records not listed yet
    for (const ach::TrackerEntry& e : *list) {
        total[e.record] += e.record ? e.tiers : 1;
        done[e.record] += e.record ? e.tiers_done : e.done;
        unseen += e.record && e.hidden && !started(e);
    }
    if (!total[1]) records = false;
    const auto choice = [&](const char* name, const char* help, bool value) {
        char label[96];
        std::snprintf(label, sizeof label, "%s  %u / %u###list%d", tr(name), done[value], total[value], value);
        if (ImGui::RadioButton(label, records == value)) records = value;
        item(tr(help));
    };
    choice("Achievements", "Milestones of this port. Unlocked ones stay unlocked on this account, whatever save you load.", false);
    if (total[1]) {
        ImGui::SameLine(0.f, ImGui::GetStyle().ItemSpacing.x * 3);
        choice("Records", "The game's own records with all their tiers. The bars follow the save you play; reached tiers stay.", true);
    }
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemSpacing.x * 3);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
    if (ImGui::BeginCombo("##show", tr(kShowNames[show]))) {
        for (int i = 0; i < kShowCount; ++i) {
            if (ImGui::Selectable(tr(kShowNames[i]), i == show)) show = i;
            if (i == show) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    item(tr("Which entries the list shows."));
    if (records && unseen) ImGui::TextDisabled(tr("%u more records appear once you make a start on them."), unseen);
    ImGui::Spacing();

    unsigned shown = 0;
    const std::string* category = nullptr;
    for (const ach::TrackerEntry& e : *list) {
        if (e.record != records) continue;
        if (e.record && e.hidden && !started(e)) continue;
        if ((show == kShowOpen && e.done) || (show == kShowDone && !e.done)) continue;
        if (!category || *category != e.category) {
            category = &e.category;
            if (!category->empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, kBar);   // as the menu's section headings
                ImGui::SeparatorText(tr(upper_first(*category).c_str()));
                ImGui::PopStyleColor();
            }
        }
        draw_row(e, item);
        ++shown;
    }
    if (!shown) ImGui::TextDisabled("%s", tr("Nothing here yet."));
}

}  // namespace nxrt::gfx
