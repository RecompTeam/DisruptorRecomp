/*
 * Disruptor's weapon list in widescreen (SLUS-00224), built by
 * 0x8003D6C0..0x8003DFA0, and its psionics list in the opposite corner.
 *
 * The list is one panel of a dozen primitives from column 18 to 126: three
 * polygons of its frame, the frame's caps, an icon and three ammunition
 * digits per weapon, and a name. The widescreen HUD squash picks a pivot per
 * primitive by thirds of the screen, and the panel crosses the first boundary
 * at column 107. Its right cap and last digit went to the centre and the rest
 * to the left edge, while the polygons were not squashed at all.
 *
 * The game links its HUD sprites to the node just below the ordering table
 * of the world, so whatever that layer holds inside the panel's box is the
 * panel and takes the panel's pivot. The name is text: the game prints it
 * afterwards as a list of its own, from a node on its stack. There are two
 * tables, one per frame buffer, and the word below names either.
 *
 * The weapon in the player's hands hangs on the same node. Its picture of the
 * moment is at the top left of texture page 15, in one sprite for the baton
 * and two for a gun. A gun stays in the middle of the screen. The baton rests
 * against the right and bottom edges, which crop its picture, and swings in
 * from the middle, so by the thirds rule it was a HUD box at rest, shrunk
 * with the HUD size about the screen's edge, and a weapon in the swing.
 */

#include "game/render/hud_widgets.h"

#include "gpu.h"
#include "gpu_ddgi.h"
#include "mod_plugins.h"

#include <cstdint>
#include <cstdlib>

namespace {

constexpr uint32_t kTablePointer = 0x80071490u;  /* gp + 0x344 */
constexpr int kHudLayers = 1;
constexpr uint32_t kListModes[2] = {2u, 3u};  /* the HUD's mode with each panel open */
/* x0, y0, x1, y1, pivot x, pivot y: the weapon list, then the psionics list. A full weapon list reaches row 198 with its name, five powers row 161. Left out: the ammunition box from column 12 and its digits from row 200, the psionic charge from row 170. */
constexpr int32_t kPanels[2][6] = {{16, 10, 128, 200, 0, 0}, {232, 10, 298, 170, 320, 0}};
constexpr int kHeldPage[2] = {15, 0};
constexpr int kPanelPage[2] = {15, 1};
constexpr int kTextStrip = 128;  /* a printed line is one picture this wide: NO of the pause menu begins at column 169 and reaches 296 */
/* The font's palette and the page its lines are printed to, as the HUD message's draw names them (0x80042914, 0x80042988). The psionic head and its digits share the palette on pages 14 and 15. */
constexpr int kTextSource[4] = {512, 177, 8, 0};

PSX_MOD_CONSTRUCTOR(register_disruptor_hud_widgets) {
    gpu_ws_set_hud_widgets(kTablePointer, kHudLayers, kPanels[0], 2);
    gpu_ws_set_hud_text_strip(kTextStrip);
    const char *strokes = std::getenv("PSX_DISRUPTOR_HUD_TEXT_STROKES");
    if (!strokes || strokes[0] != '0') {
        gpu_ws_set_hud_text_source(kTextSource[0], kTextSource[1], kTextSource[2], kTextSource[3]);
        gpu_ws_set_hud_digit_source(15, 1, 108, 160, 16, 55);
    }
    gpu_ws_set_hud_held_page(kHeldPage[0], kHeldPage[1]);
    gpu_ddgi_set_hud_widget_page(kPanelPage[0], kPanelPage[1]);
}

}  // namespace

extern "C" void disruptor_hud_widgets_mode(uint32_t mode) {
    for (int panel = 0; panel < 2; ++panel)
        if (mode == kListModes[panel]) gpu_ws_hud_widget_shown(panel);
}
