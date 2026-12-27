#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace p3fes_panels
{
struct StripPanel
{
    float z, x0, x1, y0, y1;
    bool spanning;
    int32_t firstSlot; // the first draw of the panel: what it holds is drawn after it
};

inline bool spansDialogue(float x0, float x1)
{
    constexpr float width = 640.0f;
    return x0 >= -0.5f && x0 <= 0.15f * width && x1 >= 0.85f * width && x1 <= width + 0.5f;
}

// Group one candidate texture's touching quads. Coordinates are in guest pixels.
// The caller reuses scratch buffers across frames.
inline void appendPanels(float z, const std::vector<int32_t> &panelSlots,
                         const std::vector<std::array<float, 4>> &drawBox,
                         std::vector<int32_t> &panelRoot, std::vector<int32_t> &rootPanel,
                         std::vector<StripPanel> &stripPanels, std::vector<int32_t> &drawStripPanel)
{
    panelRoot.resize(panelSlots.size());
    for (size_t i = 0; i < panelRoot.size(); ++i)
        panelRoot[i] = static_cast<int32_t>(i);
    const auto find = [&](int32_t i) {
        while (panelRoot[static_cast<size_t>(i)] != i)
            i = panelRoot[static_cast<size_t>(i)] = panelRoot[static_cast<size_t>(panelRoot[static_cast<size_t>(i)])];
        return i;
    };
    // Pieces of one box lie edge to edge (they touch on one axis and overlap on the other); a box drawn on
    // top of another one, or its shadow offset by a few units, overlaps on both and is another panel.
    constexpr float kTouch = 1.5f;
    for (size_t i = 0; i < panelSlots.size(); ++i)
        for (size_t j = i + 1; j < panelSlots.size(); ++j)
        {
            const auto &a = drawBox[static_cast<size_t>(panelSlots[i])], &b = drawBox[static_cast<size_t>(panelSlots[j])];
            const float overlapX = std::min(a[1], b[1]) - std::max(a[0], b[0]);
            const float overlapY = std::min(a[3], b[3]) - std::max(a[2], b[2]);
            if (overlapX >= -kTouch && overlapY >= -kTouch && (overlapX <= kTouch || overlapY <= kTouch))
                panelRoot[static_cast<size_t>(find(static_cast<int32_t>(i)))] = find(static_cast<int32_t>(j));
        }
    const size_t first = stripPanels.size();
    rootPanel.assign(panelSlots.size(), -1);
    for (size_t i = 0; i < panelSlots.size(); ++i)
    {
        const int32_t root = find(static_cast<int32_t>(i));
        const auto &box = drawBox[static_cast<size_t>(panelSlots[i])];
        int32_t &panel = rootPanel[static_cast<size_t>(root)];
        if (panel < 0)
        {
            stripPanels.push_back({z, box[0], box[1], box[2], box[3], false, panelSlots[i]});
            panel = static_cast<int32_t>(stripPanels.size() - 1);
        }
        StripPanel &group = stripPanels[static_cast<size_t>(panel)];
        group.x0 = std::min(group.x0, box[0]); group.x1 = std::max(group.x1, box[1]);
        group.y0 = std::min(group.y0, box[2]); group.y1 = std::max(group.y1, box[3]);
        group.firstSlot = std::min(group.firstSlot, panelSlots[i]);
    }
    // A repeated glyph may reach both margins in aggregate. Only retain
    // satellite panels (e.g. choices) if the same texture built a wide box.
    bool hasDialogue = false;
    for (size_t i = first; i < stripPanels.size(); ++i)
    {
        StripPanel &group = stripPanels[i];
        group.spanning = spansDialogue(group.x0, group.x1);
        hasDialogue |= group.spanning;
    }
    if (!hasDialogue)
    {
        stripPanels.resize(first);
        return;
    }
    for (size_t i = 0; i < panelSlots.size(); ++i)
        drawStripPanel[static_cast<size_t>(panelSlots[i])] =
            rootPanel[static_cast<size_t>(find(static_cast<int32_t>(i)))];
}

// Is this draw content of a separate box (a choice in the choice box)? The portrait and the
// message behind that box can have their centre inside it too, but they are drawn before it.
inline bool insideLoosePanel(const std::vector<StripPanel> &stripPanels, float z,
                             const std::array<float, 4> &box, int32_t slot)
{
    const float x = 0.5f * (box[0] + box[1]), y = 0.5f * (box[2] + box[3]);
    for (const StripPanel &panel : stripPanels)
        if (!panel.spanning && panel.z == z && slot > panel.firstSlot &&
            x >= panel.x0 && x <= panel.x1 && y >= panel.y0 && y <= panel.y1)
            return true;
    return false;
}

// A little piece in the box's own picture that lies on the box: the arrow that asks for the button. While it bounces it
// touches the box's lower border in one picture and not in the next, and it has to stay where the box is in all of them.
inline bool smallOnBox(const std::vector<StripPanel> &stripPanels, const StripPanel &piece)
{
    constexpr float kSmall = 45.0f;
    if (piece.spanning || piece.x1 - piece.x0 >= kSmall || piece.y1 - piece.y0 >= kSmall)
        return false;
    const float x = 0.5f * (piece.x0 + piece.x1), y = 0.5f * (piece.y0 + piece.y1);
    for (const StripPanel &panel : stripPanels)
        if (panel.spanning && panel.z == piece.z && x >= panel.x0 && x <= panel.x1 && y >= panel.y0 && y <= panel.y1)
            return true;
    return false;
}

// The first letter of the line of text this one stands in (itself, if it is no letter or the first). Two halves of a letter
// start at the same place.
inline size_t startOfLine(const std::vector<std::array<float, 4>> &drawBox, const std::vector<int32_t> &drawLayer, size_t slot)
{
    constexpr float kLetter = 45.0f, kSpace = 64.0f, kBase = 6.0f;
    const auto letter = [&](size_t s) { return drawBox[s][1] - drawBox[s][0] < kLetter && drawBox[s][3] - drawBox[s][2] < kLetter; };
    const float y = drawBox[slot][2];
    while (slot > 0u && letter(slot) && drawLayer[slot - 1u] == drawLayer[slot] && letter(slot - 1u) && std::fabs(drawBox[slot - 1u][2] - y) <= kBase &&
           drawBox[slot - 1u][0] <= drawBox[slot][0] && drawBox[slot - 1u][0] > drawBox[slot][0] - kSpace)
        --slot;
    return slot;
}

enum class Side : uint8_t { None, Left, Right };

// The HELP window of the tutorials: a light band across the picture, "HELP" and its text at the band's left end, and a
// large dark triangle without a texture in the top left and in the bottom right corner. The message task draws all of it
// and nothing else in that window has such a triangle, so the triangle tells that it is up, whatever else the picture holds.
inline bool isHelpCorner(const std::array<float, 4> &box, size_t vertices, bool textured)
{
    return !textured && vertices == 3u && box[1] - box[0] >= 100.0f && box[3] - box[2] >= 60.0f;
}

// Its pieces, one by one: what runs across the picture is stretched (None); the rest keeps its shape, at the left end
// (the triangle above, "HELP", the letters, the caps of the band) or at the right one (the triangle below, the arrow).
inline Side helpSide(const std::array<float, 4> &box, size_t vertices, bool textured, float width)
{
    if (box[1] - box[0] >= 0.9f * width)
        return Side::None;
    if (isHelpCorner(box, vertices, textured))
        return 0.5f * (box[0] + box[1]) < 0.5f * width ? Side::Left : Side::Right;
    return box[0] >= 0.9f * width ? Side::Right : Side::Left;
}

// Corner elements of the HUD, whatever layers their pieces are in: the Tartarus map takes five layers, one of
// them shared with the date in the opposite corner, and only its mask reaches the edge of the screen. Draws
// whose boxes touch are one element. It belongs to the edge it touches, or to the edge it nearly touches when
// it is a narrow column of icons (the party portraits, one above the other, end 11 units before it). Anything wider stays where the layer rules
// put it. `side` gets one entry per slot in `slots`.
inline void pinCorners(const std::vector<int32_t> &slots, const std::vector<std::array<float, 4>> &drawBox,
                       float width, std::vector<int32_t> &root, std::vector<std::array<float, 4>> &extent,
                       std::vector<Side> &side)
{
    constexpr float kJoin = 6.0f, kEdge = 0.5f, kMargin = 16.0f;
    root.resize(slots.size());
    extent.assign(slots.size(), {1e9f, -1e9f, 1e9f, -1e9f});
    side.assign(slots.size(), Side::None);
    for (size_t i = 0; i < root.size(); ++i)
        root[i] = static_cast<int32_t>(i);
    const auto find = [&](int32_t i) {
        while (root[static_cast<size_t>(i)] != i)
            i = root[static_cast<size_t>(i)] = root[static_cast<size_t>(root[static_cast<size_t>(i)])];
        return i;
    };
    const auto box = [&](size_t i) -> const std::array<float, 4> & { return drawBox[static_cast<size_t>(slots[i])]; };
    for (size_t i = 0; i < slots.size(); ++i)
        for (size_t j = i + 1; j < slots.size(); ++j)
        {
            const auto &a = box(i), &b = box(j);
            if (a[0] <= b[1] + kJoin && b[0] <= a[1] + kJoin && a[2] <= b[3] + kJoin && b[2] <= a[3] + kJoin)
                root[static_cast<size_t>(find(static_cast<int32_t>(i)))] = find(static_cast<int32_t>(j));
        }
    for (size_t i = 0; i < slots.size(); ++i)
    {
        auto &e = extent[static_cast<size_t>(find(static_cast<int32_t>(i)))];
        e = {std::min(e[0], box(i)[0]), std::max(e[1], box(i)[1]), std::min(e[2], box(i)[2]), std::max(e[3], box(i)[3])};
    }
    for (size_t i = 0; i < slots.size(); ++i)
    {
        const auto &e = extent[static_cast<size_t>(find(static_cast<int32_t>(i)))];
        const float w = e[1] - e[0], h = e[3] - e[2];
        const bool icon = w >= 40.0f && w <= 100.0f && h >= 40.0f;
        const float reach = icon ? kMargin : kEdge;
        const bool left = e[0] <= reach, right = e[1] >= width - reach;
        if (left != right && std::min(e[1], width) - std::max(e[0], 0.0f) <= 0.6f * width)
            side[i] = left ? Side::Left : Side::Right;
    }
}
} // namespace p3fes_panels
