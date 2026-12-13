#pragma once

/* The expanding Phase rings are overlay rectangles separate from the travelling projectiles. */
static inline int phase_ring(uint16_t page, uint16_t x, uint16_t y, const int limits[4]) {
    if ((page & 0x1ffu) != 0x8fu || x != 512 || (y != 172 && y != 173) || limits[0] != 0) return 0;
    const int width = limits[2] + 1, height = limits[3] - limits[1] + 1;
    if (limits[1] == 52) return (width == 58 && height == 56) || (width == 56 && height == 54) ||
                                (width == 24 && height == 20);
    if (limits[1] == 50) return (width == 24 && height == 18) || (width == 22 && height == 16);
    return limits[1] == 51 && width == 22 && height == 16;
}

/* Each 64x64 Zodiac frame consists of four 32x32 indexed tiles. Three atlas slots precede the last two frames. */
static inline int zodiac_tile(uint16_t page, uint16_t x, uint16_t y, const int limits[4]) {
    const int bank = (page & 0x1ffu) - 0x25;
    if (x != 320 || y != 84 || bank < 0 || bank > 2 || limits[0] % 64 || limits[1] % 32 ||
        limits[2] - limits[0] != 31 || limits[3] - limits[1] != 31) return -1;
    const int tile = limits[1] / 32 * 12 + bank * 4 + limits[0] / 64;
    if (tile >= 24 && (tile < 27 || tile >= 35)) return -1;
    return tile;
}

#define PSX_ZODIAC_GLSL \
    "vec3 zodiac_pixel(ivec2 cell,int first){\n" \
    "  cell &= ivec2(63);\n" \
    "  int tile=first+(cell.x>>5)+2*(cell.y>>5);\n" \
    "  int word=vram_at(320+(tile%12)*16+((cell.x&31)>>2),(tile/12)*32+(cell.y&31));\n" \
    "  return col5(vram_at(v_clut.x+((word>>((cell.x&3)*4))&15),g_row));\n" \
    "}\n" \
    "vec3 zodiac_frame(vec2 p,int frame){\n" \
    "    int first=4*frame+(frame>=6?3:0);\n" \
    "    ivec2 cell=ivec2(floor(p)); vec2 f=fract(p);\n" \
    "    return mix(mix(zodiac_pixel(cell,first),zodiac_pixel(cell+ivec2(1,0),first),f.x),\n" \
    "            mix(zodiac_pixel(cell+ivec2(0,1),first),zodiac_pixel(cell+ivec2(1),first),f.x),f.y);\n" \
    "}\n"

/* Drops travel about five texels upward between stamps. Align their cores before blending the original greens. */
#define PSX_ZODIAC_SAMPLE \
    "  if(v_material_animation.x==8. && u_semipass<3){\n" \
    "    int tag=int(v_material_animation.y), tile=tag&63, index=tile<24?tile:tile-3;\n" \
    "    vec2 local=sample_uv-vec2(v_limits.xy)-.5;\n" \
    "    vec2 screen=local+32.*vec2((tag>>8)&15,(tag>>12)&7);\n" \
    "    vec2 p=local+32.*vec2(index&1,(index>>1)&1);\n" \
    "    p+=vec2(1.6*sin(screen.y*.077+screen.x*.014),8.*sin(screen.x*.057)+3.*sin(screen.x*.129));\n" \
    "    float phase=(float((tag>>6)&3)-u_blast_before)*.25;\n" \
    "    int frame=((index>>2)+int(floor(phase))+8)&7;\n" \
    "    float t=fract(phase); vec2 travel=vec2(0.,frame==7?0.:5.5);\n" \
    "    rgb=mix(zodiac_frame(p+t*travel,frame),zodiac_frame(p-(1.-t)*travel,(frame+1)&7),t);\n" \
    "    stp=1;return any(greaterThan(rgb,vec3(0.)));\n" \
    "  }\n"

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
