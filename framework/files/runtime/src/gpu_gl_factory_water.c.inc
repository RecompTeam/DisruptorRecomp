static int s_level_material_mission;
static int s_level_material_record_mission;
static uint32_t s_factory_water_ticks;
static uint32_t s_shock_strip;
static uint32_t s_psionic_timers;

#define FORTRESS_WATER_PATCH_UNIT 13

static GLuint s_fortress_water_patch;

static const uint16_t fortress_water_patch_entries[][2] = {
    {   0, 0x5218u}, {   9, 0x3F0Au}, {  10, 0x3F0Au}, {  11, 0x3F0Au}, {  12, 0x0A85u},
    {  13, 0x0A02u}, {  22, 0x850Au}, {  26, 0x0239u}, {  48, 0x1892u}, {  82, 0x0A02u},
    {  83, 0x391Fu}, {  95, 0x0746u}, { 105, 0x0746u}, { 106, 0x0746u}, { 107, 0x0746u},
    { 108, 0x0746u}, { 109, 0x1807u}, { 118, 0x0239u}, { 122, 0x850Au}, { 178, 0x1807u},
    { 179, 0x2718u}, { 224, 0x021Cu}, { 229, 0x9D79u}, { 230, 0x7900u}, { 319, 0x4615u},
    { 320, 0x380Au}, { 325, 0x2419u}, { 326, 0x7724u}, { 415, 0x003Du}, { 501, 0xB12Fu},
    { 511, 0x4302u}, { 512, 0x9D00u}, { 519, 0x7519u}, { 585, 0x0746u}, { 587, 0x5246u},
    { 588, 0x5207u}, { 596, 0x0E2Bu}, { 599, 0x020Au}, { 600, 0x020Au}, { 601, 0x023Fu},
    { 602, 0x9218u}, { 611, 0x391Fu}, { 633, 0x8502u}, { 634, 0x8502u}, { 681, 0x5218u},
    { 683, 0x0A02u}, { 684, 0x8502u}, { 692, 0x1F39u}, { 695, 0x391Fu}, { 696, 0x391Fu},
    { 697, 0x021Fu}, { 698, 0x0239u}, { 707, 0x020Au}, { 729, 0x5207u}, { 730, 0x5207u},
    { 779, 0x5D1Fu}, { 792, 0x0A3Fu}, { 804, 0x5A46u}, { 805, 0x520Au}, { 806, 0x3F0Au},
    { 807, 0x0A02u}, { 808, 0x0A02u}, { 809, 0x0718u}, { 810, 0x4607u}, { 811, 0x5A46u},
    { 812, 0x4607u}, { 818, 0x1883u}, { 825, 0x2479u}, { 851, 0x821Cu}, { 875, 0x3902u},
    { 888, 0x5502u}, { 900, 0x1576u}, { 901, 0x5A15u}, { 902, 0xC415u}, { 903, 0x5415u},
    { 904, 0x07C4u}, { 905, 0x5415u}, { 906, 0xC415u}, { 907, 0x1576u}, { 908, 0xC415u},
    { 914, 0x5207u}, { 921, 0x1C0Au}, { 947, 0x430Eu}, { 965, 0x3902u}, { 977, 0x8A2Bu},
    { 979, 0xC415u}, { 986, 0xC23Du}, { 988, 0xC264u}, {1000, 0x3DC2u}, {1001, 0xD440u},
    {1052, 0x3F38u}, {1061, 0x5D1Fu}, {1073, 0x7506u}, {1075, 0x5218u}, {1082, 0xC264u},
    {1084, 0xC23Du}, {1096, 0x0E43u}, {1097, 0x9D88u}, {1148, 0x8502u}, {1152, 0x5218u},
    {1161, 0x3F0Au}, {1162, 0x3F0Au}, {1163, 0x3F0Au}, {1164, 0x0A85u}, {1165, 0x0A02u},
    {1174, 0x850Au}, {1178, 0x0239u}, {1200, 0x1892u}, {1234, 0x0A02u}, {1235, 0x391Fu},
    {1247, 0x0746u}, {1257, 0x0746u}, {1258, 0x0746u}, {1259, 0x0746u}, {1260, 0x0746u},
    {1261, 0x1807u}, {1270, 0x0239u}, {1274, 0x850Au}, {1330, 0x1807u}, {1331, 0x2718u},
    {1353, 0x0239u}, {1382, 0x0A3Fu}, {1399, 0x0752u}, {1407, 0x2E9Bu}, {1408, 0x2E22u},
    {1449, 0x850Au}, {1471, 0xC415u}, {1472, 0x4607u}, {1478, 0x731Cu}, {1495, 0x5415u},
    {1581, 0x3D79u}, {1586, 0xC222u}, {1587, 0x3D7Du}, {1592, 0x1C02u}, {1628, 0x1C73u},
    {1629, 0x431Cu}, {1677, 0x2E22u}, {1682, 0x3D29u}, {1683, 0x009Du}, {1688, 0x8A19u},
    {1724, 0xA406u}, {1725, 0x7588u}, {1737, 0x0746u}, {1739, 0x5246u}, {1740, 0x5207u},
    {1748, 0x0E2Bu}, {1751, 0x020Au}, {1752, 0x020Au}, {1753, 0x023Fu}, {1754, 0x9218u},
    {1763, 0x391Fu}, {1785, 0x8502u}, {1786, 0x8502u}, {1833, 0x5218u}, {1835, 0x0A02u},
    {1836, 0x8502u}, {1844, 0x1F39u}, {1847, 0x391Fu}, {1848, 0x391Fu}, {1849, 0x021Fu},
    {1850, 0x0239u}, {1859, 0x020Au}, {1881, 0x5207u}, {1882, 0x5207u}, {1935, 0x3902u},
    {1953, 0x1576u}, {1955, 0xC415u}, {1956, 0x020Au}, {1958, 0x821Cu}, {1960, 0x2475u},
    {1962, 0x0643u}, {1963, 0x009Du}, {1964, 0x3D29u}, {1965, 0x0619u}, {1966, 0x9D79u},
    {1969, 0x7977u}, {1975, 0x3A7Cu}, {1976, 0x7C22u}, {1980, 0x0E43u}, {1981, 0x0746u},
    {1993, 0x5D02u}, {2031, 0x5D1Fu}, {2049, 0x5A46u}, {2051, 0x3F0Au}, {2052, 0x0619u},
    {2054, 0x00FCu}, {2056, 0xC222u}, {2058, 0x8877u}, {2059, 0xC2D4u}, {2060, 0xF73Au},
    {2061, 0x431Cu}, {2062, 0x491Cu}, {2065, 0x002Eu}, {2071, 0x40B5u}, {2072, 0x407Fu},
    {2076, 0x9D29u}, {2077, 0x5502u}, {2089, 0x7519u}, {2090, 0x1892u}, {2117, 0x3902u},
    {2129, 0x8A2Bu}, {2137, 0xC415u}, {2140, 0x395Du}, {2141, 0x249Du}, {2146, 0x3D79u},
    {2147, 0xAB1Cu}, {2163, 0x430Eu}, {2164, 0x7DF7u}, {2168, 0x9D29u}, {2204, 0x3F38u},
    {2213, 0x5D1Fu}, {2225, 0x821Cu}, {2233, 0x4652u}, {2236, 0x5207u}, {2237, 0x1C73u},
    {2242, 0x7C40u}, {2243, 0x003Du}, {2259, 0x3902u}, {2260, 0xFC00u}, {2264, 0x821Cu},
    {2300, 0x8502u}, {2304, 0x5218u}, {2313, 0x3F0Au}, {2314, 0x3F0Au}, {2315, 0x3F0Au},
    {2316, 0x0A85u}, {2317, 0x0A02u}, {2326, 0x850Au}, {2330, 0x0239u}, {2352, 0x1892u},
    {2386, 0x0A02u}, {2387, 0x391Fu}, {2399, 0x0746u}, {2409, 0x0746u}, {2410, 0x0746u},
    {2411, 0x0746u}, {2412, 0x0746u}, {2413, 0x1807u}, {2422, 0x0239u}, {2426, 0x850Au},
    {2482, 0x1807u}, {2483, 0x2718u}, {2544, 0x8502u}, {2551, 0x3D9Du}, {2552, 0x9D88u},
    {2557, 0x5D02u}, {2566, 0x2EE3u}, {2640, 0x5207u}, {2647, 0x3D22u}, {2648, 0x293Du},
    {2653, 0x249Du}, {2662, 0x2A24u}, {2720, 0x9D19u}, {2721, 0x0A18u}, {2730, 0x9D00u},
    {2735, 0x7700u}, {2736, 0x007Du}, {2740, 0x0613u}, {2741, 0x7700u}, {2742, 0x002Eu},
    {2743, 0x7577u}, {2745, 0x7700u}, {2746, 0x7700u}, {2816, 0x3D22u}, {2817, 0x8A19u},
    {2826, 0x7543u}, {2831, 0x0682u}, {2832, 0x061Cu}, {2836, 0x260Au}, {2837, 0x1126u},
    {2838, 0x4411u}, {2839, 0x1C0Au}, {2841, 0x061Cu}, {2842, 0x4302u}, {2889, 0x0746u},
    {2891, 0x5246u}, {2892, 0x5207u}, {2900, 0x0E2Bu}, {2903, 0x020Au}, {2904, 0x020Au},
    {2905, 0x023Fu}, {2906, 0x9218u}, {2915, 0x391Fu}, {2937, 0x8502u}, {2938, 0x8502u},
    {2985, 0x5218u}, {2987, 0x0A02u}, {2988, 0x8502u}, {2996, 0x1F39u}, {2999, 0x391Fu},
    {3000, 0x391Fu}, {3001, 0x021Fu}, {3002, 0x0239u}, {3011, 0x020Au}, {3033, 0x5207u},
    {3034, 0x5207u}, {3093, 0x5D1Fu}, {3095, 0x1852u}, {3096, 0x5415u}, {3105, 0x2479u},
    {3106, 0x7577u}, {3114, 0x1C0Au}, {3115, 0x0285u}, {3120, 0x4615u}, {3121, 0x3F46u},
    {3122, 0x0A18u}, {3189, 0x3927u}, {3191, 0x8327u}, {3192, 0x0752u}, {3201, 0x1943u},
    {3202, 0x0A07u}, {3209, 0x1C82u}, {3210, 0x7577u}, {3211, 0x7729u}, {3216, 0x1C06u},
    {3217, 0x7577u}, {3218, 0x0E75u}, {3269, 0x3902u}, {3281, 0x1883u}, {3286, 0x249Du},
    {3289, 0xBE06u}, {3290, 0x550Au}, {3298, 0x003Du}, {3304, 0x3D9Du}, {3305, 0x7719u},
    {3306, 0x0E43u}, {3317, 0x550Au}, {3320, 0x0B79u}, {3321, 0x9D3Du}, {3323, 0x1F39u},
    {3356, 0x3F38u}, {3365, 0x5D1Fu}, {3377, 0x5246u}, {3382, 0x2487u}, {3385, 0x003Du},
    {3386, 0x88D8u}, {3394, 0x8A43u}, {3400, 0x402Fu}, {3401, 0x2240u}, {3402, 0xC264u},
    {3413, 0x06BEu}, {3416, 0xBE06u}, {3417, 0xBEABu}, {3419, 0x0E2Bu}, {3452, 0x8502u},
};

static void fortress_water_patch_init(void) {
    if (s_fortress_water_patch || !wide_transfer_ready()) return;
    uint16_t entries[96 * 36] = {0};
    for (size_t patch = 0; patch < sizeof(fortress_water_patch_entries) / sizeof(fortress_water_patch_entries[0]); ++patch)
        entries[fortress_water_patch_entries[patch][0]] = fortress_water_patch_entries[patch][1];

    GLuint texture = make_tex(PSXGL_R16UI, 96, 36, PSXGL_RED_INTEGER, GL_UNSIGNED_SHORT);
    const int allocated = wide_transfer_succeeded();
    if (texture && allocated) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 96, 36, PSXGL_RED_INTEGER, GL_UNSIGNED_SHORT, entries);
        if (wide_transfer_succeeded()) {
            s_fortress_water_patch = texture;
            return;
        }
    }
    if (texture) glDeleteTextures(1, &texture);
}

static void fortress_water_patch_uniforms(GLuint program) {
    p_glUniform1i(p_glGetUniformLocation(program, "u_fortress_water_patch"), FORTRESS_WATER_PATCH_UNIT);
    p_glUniform1i(p_glGetUniformLocation(program, "u_fortress_water_patch_ready"), s_fortress_water_patch != 0);
}

static void fortress_water_patch_bind(void) {
    if (!s_fortress_water_patch) return;
    p_glActiveTexture(PSXGL_TEXTURE0 + FORTRESS_WATER_PATCH_UNIT);
    glBindTexture(GL_TEXTURE_2D, s_fortress_water_patch);
    p_glActiveTexture(PSXGL_TEXTURE0);
}

static void fortress_water_patch_release(int context_current) {
    if (context_current && s_fortress_water_patch) glDeleteTextures(1, &s_fortress_water_patch);
    s_fortress_water_patch = 0;
}

void gl_renderer_set_level_materials(int mission, uint32_t ticks, uint32_t strip, uint32_t pulses) {
    int32_t words[] = {mission, 0, 0, (int32_t)(pulses & 65535u)};
    memcpy(&words[1], &ticks, sizeof(ticks));
    memcpy(&words[2], &strip, sizeof(strip));
    if (!rth_replaying()) s_level_material_record_mission = mission;
    if (rth_rec_call(RTH_LEVEL_MATERIALS, words, 4)) return;
    s_level_material_mission = mission;
    s_factory_water_ticks = ticks;
    s_shock_strip = strip;
    s_psionic_timers = pulses;
}

static int level_material(uint16_t page, uint16_t clut_x, uint16_t clut_y, const int us[3], const int vs[3]) {
    if (!s_level_material_mission || ((page >> 7) & 3) != 1 || clut_x != 320) return 0;
    const int fortress = s_level_material_mission == 13;
    const int dream = s_level_material_mission == 12;
    const int mars = s_level_material_mission == 6;
    const int io = s_level_material_mission == 9;
    if (!dream && !fortress && !mars && !io && clut_y >= 288 && clut_y < 312) return clut_y < 300 ? 1 : 2;
    const int first_row = io ? 204 : mars ? 264 : (dream || fortress ? 228 : 216);
    if (clut_y < first_row || clut_y >= first_row + 12) return 0;

    const int u = us[0] & 224, v = vs[0] & 224;
    for (int i = 1; i < 3; ++i)
        if ((us[i] & 224) != u || (vs[i] & 224) != v) return 0;
    if (dream) return psx_dream_lava_atlas_index(page, u, v) >= 0 ? 1 : 0;
    if (mars) return psx_mars_river_atlas_index(page, u, v) >= 0 ? 1 : 0;
    if (io) return psx_io_lava_atlas_index(page, u, v) >= 0 ? 1 : 0;
    if (fortress) return psx_fortress_pool_atlas_index(page, u, v) >= 0 ? 2 : 0;
    const int x = ((page & 15) * 64 + u / 2) & 1023;
    const int y = ((page & 16) * 16 + v) & 511;
    static const int corners[4][2] = {{992, 256}, {976, 384}, {976, 352}, {976, 320}};
    for (int corner = 0; corner < 4; ++corner)
        if (x == corners[corner][0] && y == corners[corner][1]) return (corner << 2) | 3;
    return 0;
}

#define FACTORY_SIGN_FRAGMENT \
    "int g_factory_sign; bool g_factory_sign_mirrored;\n" \
    "const int factory_sign_colors[16] = int[16](0, 17, 21, 46, 51, 76, 86, 94, 120, 185, 201, 4, 12, 52, 63, 172);\n" \
    "const uint factory_sign_texels[390] = uint[390](\n" \
    "  0x20000000u, 0x22444444u, 0x20000022u, 0x00025555u, 0x55555500u, 0x00052255u,\n" \
    "  0x00000000u, 0x44442000u, 0x00222244u, 0x55552000u, 0x55000002u, 0x22555555u,\n" \
    "  0x00000005u, 0x20000000u, 0x55444444u, 0x11331111u, 0x66663355u, 0x11115566u,\n" \
    "  0x00051122u, 0x00000000u, 0x44442000u, 0x11115544u, 0x33551133u, 0x55666666u,\n" \
    "  0x11221111u, 0x00000005u, 0x20000000u, 0x4444AFFFu, 0x44FA11AFu, 0x66FFF38Fu,\n" \
    "  0xFF21FFAAu, 0x0008224Fu, 0x00000000u, 0xF44A2000u, 0x11AFA44Au, 0x2A8F4AAAu,\n" \
    "  0x112A6226u, 0x22F21AA1u, 0x00000008u, 0x20000000u, 0xF24FA46Fu, 0x2FAA22A4u,\n" \
    "  0x44442F2Fu, 0x7AA122AAu, 0x000822F2u, 0x00000000u, 0x446F0000u, 0x22F4F24Fu,\n" \
    "  0x2F2FAF2Au, 0xAFFA4AA4u, 0x02AAFAA1u, 0x00000000u, 0x00000000u, 0xAA2F222Fu,\n" \
    "  0xFAAA2AAAu, 0x6AA68F8Fu, 0x2AA2882Au, 0x0000082Fu, 0x00000000u, 0xA00F0000u,\n" \
    "  0x0FA0AA2Au, 0xAA0BF0AAu, 0x002202A0u, 0x00AA2AA2u, 0x00000000u, 0x00000000u,\n" \
    "  0x2F22AFFFu, 0xA0AA0F22u, 0x022AF00Fu, 0x2AA2FFFAu, 0x000000F5u, 0x00000000u,\n" \
    "  0x00000000u, 0x00222000u, 0x00000000u, 0x11000000u, 0x00000002u, 0x00000000u,\n" \
    "  0x00000000u, 0xA2222000u, 0x0000002Au, 0x00000000u, 0x22221100u, 0x00000008u,\n" \
    "  0x00000000u, 0x20000000u, 0x002AA222u, 0x00000000u, 0x11000000u, 0x00082222u,\n" \
    "  0x00000000u, 0x00000000u, 0xAA222000u, 0x0000008Au, 0x00000000u, 0x22A13300u,\n" \
    "  0x00000009u, 0x00000000u, 0x20000000u, 0x008AAA22u, 0x00000000u, 0x33000000u,\n" \
    "  0x000922A1u, 0x00000000u, 0x00000000u, 0xAB222000u, 0x0000008Au, 0x00000000u,\n" \
    "  0x44B43300u, 0x00000002u, 0x00000000u, 0x20000000u, 0x008AAF22u, 0x00000000u,\n" \
    "  0x33000000u, 0x000244F4u, 0x00000000u, 0x00000000u, 0xAF222000u, 0x0000008Au,\n" \
    "  0x00000000u, 0x44F16600u, 0x00000005u, 0x00000000u, 0x20000000u, 0x008BBA22u,\n" \
    "  0xAAAAAA00u, 0xA6000006u, 0x000544CAu, 0x00000000u, 0x00000000u, 0xBA222000u,\n" \
    "  0xAA00002Bu, 0x0006AAAAu, 0x44CAA700u, 0x00000001u, 0x00000000u, 0x20000000u,\n" \
    "  0x2AADDA22u, 0xFFFFDDF2u, 0xD7666ECCu, 0x000144ADu, 0x00000000u, 0x00000000u,\n" \
    "  0xDA222000u, 0xDDF22AADu, 0x6ECCFFFFu, 0x99ADD366u, 0x00000004u, 0x00000000u,\n" \
    "  0x20000000u, 0xDDDDDAAAu, 0x118822FDu, 0xDDDEE666u, 0x000499ADu, 0x00000000u,\n" \
    "  0x00000000u, 0xDDDDFF00u, 0xAAFDDDDDu, 0xEA440000u, 0xDDDDDDDEu, 0x0000AABBu,\n" \
    "  0x00000000u, 0xFF222220u, 0xDDDDDDDDu, 0x7777AAFDu, 0xDDDEEA44u, 0xAABBDDDDu,\n" \
    "  0x00000888u, 0xA2200000u, 0xAAAABBFFu, 0xDDDDDDDAu, 0xEECC22AAu, 0x228AACCEu,\n" \
    "  0x081ABB22u, 0x80000000u, 0xBBFFA222u, 0xDDDAAAAAu, 0x22AADDDDu, 0xACCEEECCu,\n" \
    "  0xBB22228Au, 0x0008881Au, 0xB2222000u, 0xA2222222u, 0xFFF22BBAu, 0x3EAA8899u,\n" \
    "  0x888AAAA7u, 0x22111111u, 0x20000002u, 0x2222B222u, 0x2BBAA222u, 0x8899FFF2u,\n" \
    "  0xAAA73EAAu, 0x1111888Au, 0x00022211u, 0xAAA00000u, 0xA2200000u, 0xAA222BBAu,\n" \
    "  0x66778888u, 0x088BBAA6u, 0x01110000u, 0x20000000u, 0x00004AA2u, 0x2CC22220u,\n" \
    "  0xFFFFAA22u, 0xABB666AAu, 0x0000088Au, 0x00021111u, 0x4AA22000u, 0x22200000u,\n" \
    "  0xAA002CC2u, 0x00AAFFFFu, 0x088AABB6u, 0x11110000u, 0x20000007u, 0x00004422u,\n" \
    "  0xBBB22220u, 0xDDDD222Bu, 0x3DD60611u, 0x00000888u, 0x00071111u, 0x00224000u,\n" \
    "  0x77200000u, 0x225BBBB2u, 0x0644DDDDu, 0x08773DD4u, 0x11000000u, 0x40000007u,\n" \
    "  0x00000022u, 0xC2227720u, 0xDDFF22BCu, 0x334CC644u, 0x00000877u, 0x00071100u,\n" \
    "  0x00000000u, 0x40000000u, 0x20BCC222u, 0xC603DDFFu, 0x0006331Cu, 0x00000000u,\n" \
    "  0x00000000u, 0x00000000u, 0x22224000u, 0xDDFFFFF2u, 0x33116EEEu, 0x00000006u,\n" \
    "  0x00000000u, 0x00000000u, 0x00000000u, 0xAA222210u, 0x66AADDDDu, 0x00000644u,\n" \
    "  0x00000000u, 0x00000000u, 0x00000000u, 0x22100000u, 0xDDDDAA22u, 0x064466AAu,\n" \
    "  0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0xBB552000u, 0x66EEDDDDu,\n" \
    "  0x00000006u, 0x00000000u, 0x00000000u, 0x00000000u, 0x20000000u, 0xDDDDBB55u,\n" \
    "  0x000666EEu, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0xDD200000u,\n" \
    "  0x0AEE33AAu, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0xA0000000u,\n" \
    "  0x3377BBCAu, 0x000BBA66u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,\n" \
    "  0xBBCAA000u, 0xBA664477u, 0x0000000Bu, 0x00000000u, 0x00000000u, 0x00000000u,\n" \
    "  0xAAAAA000u, 0x4477222Au, 0xAAA66666u, 0x000000AAu, 0x00000000u, 0x00000000u,\n" \
    "  0xA0000000u, 0x222AAAAAu, 0x66666611u, 0x00AAAAA6u, 0x00000000u, 0x00000000u,\n" \
    "  0x00000000u, 0x40000000u, 0x66112222u, 0x00066666u, 0x00000000u, 0x00000000u,\n" \
    "  0x00000000u, 0x77222000u, 0x00229911u, 0x66000000u, 0x11666666u, 0x00000007u,\n" \
    "  0x00000000u, 0x20F00FAFu, 0xA9A17AFAu, 0xF000F02Au, 0x66F66AFFu, 0xAF07FFF6u,\n" \
    "  0x0000000Fu, 0x2A0F0000u, 0x1F2AA0F2u, 0xF042A9F6u, 0x66F0000Au, 0x212664F2u,\n" \
    "  0x00A26F0Au, 0x00000000u, 0xA0F22A0Fu, 0x20F0AA00u, 0x000F220Au, 0x021A00F0u,\n" \
    "  0x6F0A20A0u, 0x000000F6u, 0x6FFA0000u, 0xAA44F4F4u, 0x4A4AFFF0u, 0x666F662Fu,\n" \
    "  0xFFF40F0Fu, 0x04F33A44u, 0x00000000u, 0xA4F4A42Fu, 0x20F0AA44u, 0x662FAF4Au,\n" \
    "  0x0FAF666Fu, 0x3F44F2F4u, 0x000004F3u, 0xA22A0000u, 0x3F4AA4F4u, 0x1F7AA4F7u,\n" \
    "  0x4666F6AAu, 0xF1A63A6Au, 0x04AA6A11u, 0x00000000u, 0x44F46FFFu, 0x24A73AFAu,\n" \
    "  0xF6F1127Au, 0xA266A2FFu, 0xFF12A1A6u, 0x0000046Fu, 0x33200000u, 0x11444477u,\n" \
    "  0x88444477u, 0x66663399u, 0x77661166u, 0x04666644u, 0x00000000u, 0x44773320u,\n" \
    "  0x44771144u, 0x33998844u, 0x11666666u, 0x66447766u, 0x00000466u, 0x22200000u,\n" \
    "  0x44222222u, 0x22999922u, 0x66334422u, 0x77117777u, 0x07333311u, 0x00000000u,\n" \
    "  0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u);\n" \
    "int factory_sign_index(ivec2 point){\n" \
    "  int texel_index = point.y * 52 + point.x;\n" \
    "  uint word = factory_sign_texels[texel_index >> 3];\n" \
    "  return int((word >> uint((texel_index & 7) * 4)) & 15u);\n" \
    "}\n" \
    "vec3 factory_sign_sample(int index, vec3 original){\n" \
    "  return index == 0 ? original : col5(vram_at(v_clut.x + factory_sign_colors[index], g_row));\n" \
    "}\n" \
    "bool factory_sign_color(vec2 uv, int mode, inout vec3 rgb){\n" \
    "  if (g_row < 216 || g_row >= 228) return false;\n" \
    "  vec2 local = uv - vec2(v_sampled.xy & ivec2(224));\n" \
    "  if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(32.0)))) return false;\n" \
    "  vec2 point = (vec2(g_factory_sign & 1, g_factory_sign >> 1) + clamp(local / 31.0, 0.0, 1.0)) * 64.0;\n" \
    "  if (g_factory_sign_mirrored) point.x = 128.0 - point.x;\n" \
    "  point -= vec2(38.0, 16.0);\n" \
    "  if (any(lessThan(point, vec2(0.0))) || any(greaterThanEqual(point, vec2(52.0, 60.0)))) return false;\n" \
    "  if (mode == 0 || mode == 3) {\n" \
    "    int index = factory_sign_index(ivec2(point));\n" \
    "    if (index == 0) return false;\n" \
    "    rgb = factory_sign_sample(index, rgb);\n" \
    "    return true;\n" \
    "  }\n" \
    "  vec2 centered = max(point - 0.5, vec2(0.0));\n" \
    "  ivec2 lo = ivec2(centered), hi = min(lo + ivec2(1), ivec2(51, 59));\n" \
    "  ivec4 indices = ivec4(factory_sign_index(lo), factory_sign_index(ivec2(hi.x, lo.y)),\n" \
    "                        factory_sign_index(ivec2(lo.x, hi.y)), factory_sign_index(hi));\n" \
    "  if (all(equal(indices, ivec4(0)))) return false;\n" \
    "  vec2 weight = fract(centered);\n" \
    "  vec3 top = mix(factory_sign_sample(indices.x, rgb), factory_sign_sample(indices.y, rgb), weight.x);\n" \
    "  vec3 bottom = mix(factory_sign_sample(indices.z, rgb), factory_sign_sample(indices.w, rgb), weight.x);\n" \
    "  rgb = mix(top, bottom, weight.y);\n" \
    "  return true;\n" \
    "}\n"

/* Integer river offsets preserve the texture phase when the 16-bit tick wraps. */
#define FACTORY_WATER_FRAGMENT \
    "uniform float u_factory_water_tick;\n" \
    "uniform usampler2D u_fortress_water_patch;\n" \
    "uniform bool u_fortress_water_patch_ready;\n" \
    "int fortress_water_index(ivec2 pos, int phase, int index){\n" \
    "  if (!u_fortress_water_patch_ready) return index;\n" \
    "  ivec2 lane = (pos + ivec2(1)) & ivec2(31);\n" \
    "  bool horizontal = lane.y < 2;\n" \
    "  if (!horizontal && lane.x >= 2) return index;\n" \
    "  int across = horizontal ? pos.x : pos.y;\n" \
    "  int seam = ((horizontal ? pos.y : pos.x) + 1) % 96;\n" \
    "  int stripe = phase * 12 + (horizontal ? 0 : 6) + (seam / 32) * 2 + (seam & 31);\n" \
    "  int packed_entry = int(texelFetch(u_fortress_water_patch, ivec2(across,stripe), 0).r);\n" \
    "  return packed_entry != 0 && (packed_entry & 255) == index ? packed_entry >> 8 : index;\n" \
    "}\n" \
    "bool mars_river_palette(int row){ return row >= 264 && row < 276; }\n" \
    "bool io_lava_palette(int row){ return row >= 204 && row < 216; }\n" \
    "bool world_flow_palette(int row){ return io_lava_palette(row) || (row >= 228 && row < 240) || mars_river_palette(row); }\n" \
    "int water_clut_base(int family){\n" \
    "  if (family == 1 && io_lava_palette(v_clut.y)) return 204;\n" \
    "  if (family == 1 && mars_river_palette(v_clut.y)) return 264;\n" \
    "  return family == 1 && v_clut.y >= 240 ? 288 : (v_clut.y < 240 ? 228 : 300);\n" \
    "}\n" \
    "vec3 factory_water_texel(ivec2 pos, int side, int phase){\n" \
    "  pos = ivec2(mod(vec2(pos), float(32 * side)));\n" \
    "  if (side == 5 && phase == 1 &&\n" \
    "      ((pos.x >= 62 && pos.x < 68 && pos.y >= 9 && pos.y < 12) ||\n" \
    "       (pos.x >= 154 && pos.x < 157 && pos.y >= 106 && pos.y < 109) ||\n" \
    "       (pos.x >= 126 && pos.x < 129 && pos.y >= 133 && pos.y < 136) ||\n" \
    "       (pos.x >= 117 && pos.x < 120 && pos.y >= 152 && pos.y < 155))) phase = 0;\n" \
    "  int tile = (pos.y / 32) * side + pos.x / 32;\n" \
    "  ivec2 cell;\n" \
    "  if (side == 2) {\n" \
    "    cell = phase == 0 ? ivec2(43 - 2 * tile, 14) : ivec2(42 - 2 * tile, 13);\n" \
    "  } else if (side == 3) {\n" \
    "    int index = 15 + 9 * phase - tile;\n" \
    "    cell = ivec2(36 + index / 10, 6 + index % 10);\n" \
    "  } else {\n" \
    "    bool odd = (tile & 1) != 0;\n" \
    "    cell.x = 35 - tile / 2 - (odd && phase == 2 ? 1 : 0);\n" \
    "    cell.y = odd ? (phase == 2 ? 15 : 11 - phase) : 14 - phase;\n" \
    "  }\n" \
    "  int word = vram_at(cell.x * 16 + (pos.x & 31) / 2, cell.y * 32 + (pos.y & 31));\n" \
    "  int index = (word >> ((pos.x & 1) * 8)) & 255;\n" \
    "  if (side == 3) index = fortress_water_index(pos, phase, index);\n" \
    "  return col5(vram_at(v_clut.x + index, g_row));\n" \
    "}\n" \
    "vec2 water_sample_position(vec2 point, int side){\n" \
    "  vec2 at = point - 0.5;\n" \
    "  if (side != 3) {\n" \
    "    vec2 edge = mod(point + 16.0, 32.0) - 16.0;\n" \
    "    at = point - 0.65 * edge * (1.0 - smoothstep(vec2(0.0), vec2(3.0), abs(edge))) - 0.5;\n" \
    "  }\n" \
    "  return at;\n" \
    "}\n" \
    "vec3 factory_water_sample(vec2 point, int side, int phase){\n" \
    "  vec2 at = water_sample_position(point, side);\n" \
    "  ivec2 first = ivec2(floor(at)); vec2 weight = fract(at);\n" \
    "  vec3 top = mix(factory_water_texel(first, side, phase), factory_water_texel(first + ivec2(1, 0), side, phase), weight.x);\n" \
    "  vec3 bottom = mix(factory_water_texel(first + ivec2(0, 1), side, phase),\n" \
    "                    factory_water_texel(first + ivec2(1, 1), side, phase), weight.x);\n" \
    "  return mix(top, bottom, weight.y);\n" \
    "}\n" \
    "int dream_lava_raw(ivec2 pos, int phase){\n" \
    "  pos = pos & ivec2(63);\n" \
    "  int tile = (pos.y / 32) * 2 + pos.x / 32;\n" \
    "  int index = 2 + 23 * tile + phase;\n" \
    "  ivec2 cell = ivec2(45 - index / 10, 15 - index % 10);\n" \
    "  int word = vram_at(cell.x * 16 + (pos.x & 31) / 2, cell.y * 32 + (pos.y & 31));\n" \
    "  return vram_at(v_clut.x + ((word >> ((pos.x & 1) * 8)) & 255), g_row);\n" \
    "}\n" \
    "bool dream_lava_sample(vec2 point, int phase, out vec3 color){\n" \
    "  vec2 at = water_sample_position(point, 2);\n" \
    "  ivec2 first = ivec2(floor(at)); vec2 weight = fract(at);\n" \
    "  ivec4 colors = ivec4(dream_lava_raw(first, phase), dream_lava_raw(first + ivec2(1, 0), phase),\n" \
    "                      dream_lava_raw(first + ivec2(0, 1), phase), dream_lava_raw(first + ivec2(1, 1), phase));\n" \
    "  if (any(equal(colors, ivec4(0))) || ((colors.x | colors.y | colors.z | colors.w) & 0x8000) != 0) return false;\n" \
    "  color = mix(mix(col5(colors.x), col5(colors.y), weight.x), mix(col5(colors.z), col5(colors.w), weight.x), weight.y);\n" \
    "  return true;\n" \
    "}\n" \
    "bool dream_lava_color(vec2 point, float time, out vec3 color){\n" \
    "  if (!dream_lava_sample(point + vec2(48.0, -288.0) * time, 0, color)) return false;\n" \
    "  float detail = 0.20 * (1.0 - smoothstep(0.5, 1.8, g_lava_footprint));\n" \
    "  if (detail > 0.0) {\n" \
    "    vec2 ripple = mat2(2.0, 1.0, -1.0, 2.0) * point + vec2(-173.0, -391.0) * time;\n" \
    "    vec3 fine;\n" \
    "    if (!dream_lava_sample(ripple, 11, fine)) return false;\n" \
    "    color = mix(color, fine, detail);\n" \
    "  }\n" \
    "  return true;\n" \
    "}\n" \
    "int mars_river_raw(ivec2 pos){\n" \
    "  pos = pos & ivec2(63);\n" \
    "  int index = 17 + 23 * ((pos.y / 32) * 2 + pos.x / 32);\n" \
    "  ivec2 cell = ivec2(45 - index / 10, 15 - index % 10);\n" \
    "  int word = vram_at(cell.x * 16 + (pos.x & 31) / 2, cell.y * 32 + (pos.y & 31));\n" \
    "  return vram_at(v_clut.x + ((word >> ((pos.x & 1) * 8)) & 255), g_row);\n" \
    "}\n" \
    "bool mars_river_sample(vec2 point, out vec3 color){\n" \
    "  vec2 at = point - 0.5;\n" \
    "  ivec2 first = ivec2(floor(at)); vec2 weight = fract(at);\n" \
    "  ivec4 colors = ivec4(mars_river_raw(first), mars_river_raw(first + ivec2(1, 0)),\n" \
    "                      mars_river_raw(first + ivec2(0, 1)), mars_river_raw(first + ivec2(1, 1)));\n" \
    "  if (any(equal(colors, ivec4(0))) || ((colors.x | colors.y | colors.z | colors.w) & 0x8000) != 0) return false;\n" \
    "  color = mix(mix(col5(colors.x), col5(colors.y), weight.x), mix(col5(colors.z), col5(colors.w), weight.x), weight.y);\n" \
    "  return true;\n" \
    "}\n" \
    "bool mars_river_color(vec2 point, float tick, out vec3 color){\n" \
    "  float detail = 1.0 - smoothstep(1.0, 2.4, g_lava_footprint);\n" \
    "  vec3 mean;\n" \
    "  if (detail < 1.0) {\n" \
    "    int average = vram_at(v_clut.x + 5, g_row);\n" \
    "    if (average == 0 || (average & 0x8000) != 0) return false;\n" \
    "    mean = col5(average);\n" \
    "    if (detail <= 0.0) { color = mean; return true; }\n" \
    "  }\n" \
    "  vec2 drift = point * 1.25 + vec2(96.0, -160.0) * (tick / 1024.0);\n" \
    "  vec2 bend = sin(6.2831853 * fract(vec2((drift.y + 0.5 * drift.x) / 64.0 + tick / 128.0,\n" \
    "                                       (drift.x - 0.25 * drift.y) / 64.0 - tick / 256.0)));\n" \
    "  if (!mars_river_sample(drift + bend * vec2(3.0, 2.25), color)) return false;\n" \
    "  if (detail < 1.0) color = mix(mean, color, detail);\n" \
    "  return true;\n" \
    "}\n" \
    "int io_lava_raw(ivec2 pos, int phase){\n" \
    "  pos = ivec2(mod(vec2(pos), 96.0));\n" \
    "  int index = 5 * ((pos.y / 32) * 3 + pos.x / 32) + phase;\n" \
    "  int address = 26 + index + (index >= 4 ? 6 : 0) + (index >= 8 ? 3 : 0) +\n" \
    "                (index >= 15 ? 3 : 0) + (index >= 22 ? 3 : 0) + (index >= 29 ? 3 : 0);\n" \
    "  ivec2 cell = ivec2(63 - address / 10, 15 - address % 10);\n" \
    "  int word = vram_at(cell.x * 16 + (pos.x & 31) / 2, cell.y * 32 + (pos.y & 31));\n" \
    "  return vram_at(v_clut.x + ((word >> ((pos.x & 1) * 8)) & 255), g_row);\n" \
    "}\n" \
    "bool io_lava_sample(vec2 point, int phase, out vec3 color){\n" \
    "  vec2 at = point - 0.5;\n" \
    "  ivec2 first = ivec2(floor(at)); vec2 weight = fract(at);\n" \
    "  ivec4 colors = ivec4(io_lava_raw(first, phase), io_lava_raw(first + ivec2(1, 0), phase),\n" \
    "                      io_lava_raw(first + ivec2(0, 1), phase), io_lava_raw(first + ivec2(1, 1), phase));\n" \
    "  if (any(equal(colors, ivec4(0))) || ((colors.x | colors.y | colors.z | colors.w) & 0x8000) != 0) return false;\n" \
    "  color = mix(mix(col5(colors.x), col5(colors.y), weight.x), mix(col5(colors.z), col5(colors.w), weight.x), weight.y);\n" \
    "  return true;\n" \
    "}\n" \
    "bool io_lava_color(vec2 point, float tick, out vec3 color){\n" \
    "  float detail = 1.0 - smoothstep(0.9, 2.4, g_lava_footprint);\n" \
    "  vec3 mean;\n" \
    "  if (detail < 1.0) {\n" \
    "    int average = vram_at(v_clut.x, g_row);\n" \
    "    if (average == 0 || (average & 0x8000) != 0) return false;\n" \
    "    mean = col5(average);\n" \
    "    if (detail <= 0.0) { color = mean; return true; }\n" \
    "  }\n" \
    "  vec2 drift = point + vec2(48.0, -96.0) * (tick / 1024.0);\n" \
    "  vec2 bend = sin(6.2831853 * fract(vec2((drift.y + 0.5 * drift.x) / 96.0 + tick / 256.0,\n" \
    "                                       (drift.x - 0.25 * drift.y) / 96.0 - tick / 512.0)));\n" \
    "  drift += bend * vec2(2.25, 1.6);\n" \
    "  // A 64-tick visual cycle is close to the original 60 and wraps exactly with the retained clock.\n" \
    "  float cycle = mod(tick, 64.0) * (5.0 / 64.0);\n" \
    "  int phase = int(floor(cycle));\n" \
    "  if (!io_lava_sample(drift, phase, color)) return false;\n" \
    "  if (fract(cycle) > 0.0) {\n" \
    "    vec3 following;\n" \
    "    if (!io_lava_sample(drift, (phase + 1) % 5, following)) return false;\n" \
    "    color = mix(color, following, fract(cycle));\n" \
    "  }\n" \
    "  if (detail < 1.0) color = mix(mean, color, detail);\n" \
    "  return true;\n" \
    "}\n" \
    "bool factory_water_color(vec2 uv, int family, out vec3 color){\n" \
    "  ivec2 origin = v_sampled.xy & ivec2(224);\n" \
    "  if (any(notEqual(origin, v_sampled.zw & ivec2(224)))) return false;\n" \
    "  ivec2 pixel = (ivec2(v_tpage.x * 2, v_tpage.y) + origin) & ivec2(2047, 511);\n" \
    "  int x = pixel.x / 32, y = pixel.y / 32;\n" \
    "  if (family == 1 && io_lava_palette(v_clut.y)) {\n" \
    "    int address = (63 - x) * 10 + 15 - y;\n" \
    "    if (y < 6 || y >= 16 || address < 26 || address > 88 ||\n" \
    "        (address >= 30 && address < 36) || (address >= 40 && address < 43) ||\n" \
    "        (address >= 50 && address < 53) || (address >= 60 && address < 63) ||\n" \
    "        (address >= 70 && address < 73)) return false;\n" \
    "    float tick = u_factory_water_tick > 0.0 ? u_factory_water_tick - 1.0 : v_material_animation.y;\n" \
    "    return io_lava_color(g_lava_point, tick, color);\n" \
    "  }\n" \
    "  if (family == 1 && mars_river_palette(v_clut.y)) {\n" \
    "    int address = (45 - x) * 10 + 15 - y;\n" \
    "    if (y < 6 || y >= 16 || address < 17 || address > 112 || (address >= 106 && address < 110)) return false;\n" \
    "    float tick = u_factory_water_tick > 0.0 ? u_factory_water_tick - 1.0 : v_material_animation.y;\n" \
    "    return mars_river_color(g_lava_point, tick, color);\n" \
    "  }\n" \
    "  int side, tile, phase = 0;\n" \
    "  bool dream = family == 1 && v_clut.y < 240;\n" \
    "  if (dream) {\n" \
    "    int index = (45 - x) * 10 + 13 - y;\n" \
    "    if (y < 6 || y >= 16 || index < 0 || index >= 92) return false;\n" \
    "    side = 2; tile = index / 23;\n" \
    "  } else if (family == 1) {\n" \
    "    side = 2;\n" \
    "    if (y >= 6 && y <= 14 && x >= 36 && x <= 43) tile = (42 + (x & 1) - x) / 2;\n" \
    "    else if (y == 15 && x >= 35 && x <= 42) tile = (42 - (x & 1) - x) / 2;\n" \
    "    else return false;\n" \
    "  } else if (water_clut_base(family) == 228) {\n" \
    "    int index = (x - 36) * 10 + y - 13;\n" \
    "    if (y < 6 || y >= 16 || index < 0 || index >= 27) return false;\n" \
    "    side = 3; tile = 8 - index % 9; phase = index / 9;\n" \
    "  } else {\n" \
    "    side = 5;\n" \
    "    if (x < 23 || x > 35) return false;\n" \
    "    if (y >= 12 && y <= 14) { tile = 2 * (35 - x); phase = 14 - y; }\n" \
    "    else if (y == 10 || y == 11) { tile = 2 * (35 - x) + 1; phase = 11 - y; }\n" \
    "    else if (y == 15 && x <= 34) { tile = 2 * (34 - x) + 1; phase = 2; }\n" \
    "    else return false;\n" \
    "    if (tile >= 25) return false;\n" \
    "  }\n" \
    "  vec2 local = clamp((uv - vec2(origin)) / 31.0, 0.0, 1.0);\n" \
    "  vec2 point = (vec2(tile % side, tile / side) + local) * 32.0;\n" \
    "  if (side == 3) {\n" \
    "    int shift = int(v_material_animation.y);\n" \
    "    point += 32.0 * vec2(shift % 3, shift / 3);\n" \
    "  }\n" \
    "  if (family == 2) { color = factory_water_sample(point, side, phase); return true; }\n" \
    "  float tick = u_factory_water_tick > 0.0 ? u_factory_water_tick - 1.0 : v_material_animation.y;\n" \
    "  float time = tick / 1024.0;\n" \
    "  if (dream) return dream_lava_color(g_lava_point, time, color);\n" \
    "  vec3 broad = factory_water_sample(point + vec2(0.0, -790.0) * time, side, 0);\n" \
    "  float footprint = max(length(g_dx), length(g_dy));\n" \
    "  float detail = 0.19 * (1.0 - smoothstep(0.6, 2.0, footprint));\n" \
    "  color = broad;\n" \
    "  if (detail > 0.0) {\n" \
    "    vec2 ripple = mat2(2.0, 1.0, -1.0, 2.0) * point + vec2(679.0, -1922.0) * time;\n" \
    "    color = mix(broad, factory_water_sample(ripple, side, 1), detail);\n" \
    "  }\n" \
    "  float visibility = float(299 - g_row) * (1.0 / 11.0);\n" \
    "  float value = dot(color, vec3(0.299, 0.587, 0.114));\n" \
    "  color = mix(color, mix(vec3(value), color, 0.88) * 0.86, visibility);\n" \
    "  return true;\n" \
    "}\n"
