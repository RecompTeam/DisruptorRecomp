#pragma once

/* The 122 by 57 housing and 36 by 17 panel share a page. Only the housing needs backing. */
static int hud_panel_backing(uint16_t page, uint16_t x, uint16_t y, const int limits[4]) {
    return (page & 0x1ffu) == 0x8fu && x == 512 && y == 172 &&
           limits[0] == 0 && limits[1] == 0 && limits[2] == 121 && limits[3] == 56;
}

/* The panel's translucent rims look through the two cutouts onto the world. Extend the nearest side in each row. */
#define PSX_PANEL_BACKING \
    "  if(v_material_animation.x==4.){\n" \
    "    ivec2 at=ivec2(floor(sample_uv));\n" \
    "    if(at.y>=7 && at.y<=23 && ((at.x>=60 && at.x<=68) || (at.x>=85 && at.x<=94))){\n" \
    "      int value=fetch_texel(at.x,at.y);\n" \
    "      if(value==0){\n" \
    "        int left=at.x<70 ? (at.y<10 ? 61 : at.y<19 ? 60 : 59) : (at.y<15 ? 84 : 85);\n" \
    "        int right=at.x<70 ? (at.y<22 ? 69 : 68) : (at.y==7 ? 91 : at.y<12 ? 93 : at.y<22 ? 94 : 95);\n" \
    "        value=fetch_texel(at.x-left<=right-at.x ? left : right,at.y);\n" \
    "      }\n" \
    "      if(value!=0){rgb=col5(value);stp=0;return true;}\n" \
    "    }\n" \
    "  }\n"
