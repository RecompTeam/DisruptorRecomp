#ifndef PSX_GPU_DEPTH_COVERAGE_H
#define PSX_GPU_DEPTH_COVERAGE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PSX_COVERAGE_TILE 16
#define PSX_COVERAGE_WORDS_W 1024
#define PSX_COVERAGE_WORDS_H 512
#define PSX_COVERAGE_TILES_X (PSX_COVERAGE_WORDS_W / PSX_COVERAGE_TILE)
#define PSX_COVERAGE_TILES_Y (PSX_COVERAGE_WORDS_H / PSX_COVERAGE_TILE)
#define PSX_COVERAGE_CACHE 4096
#define PSX_COVERAGE_PALETTES 256

typedef struct {
    uint64_t revision;
    uint64_t indices8[4];
    uint16_t indices4, known[PSX_COVERAGE_TILE];
    uint8_t summary, nonzero, non_stp;
} PsxCoverageTile;

typedef struct {
    uint16_t tx, ty, cx, cy, u0, v0, u1, v1, depth, rows, non_stp;
} PsxCoverageKey;

typedef struct {
    uint16_t x, y, rows, depth, non_stp;
} PsxCoveragePaletteKey;

typedef struct {
    PsxCoverageKey key;
    uint64_t revision, checked_at;
    int valid, covered;
} PsxCoverageEntry;

typedef struct {
    PsxCoveragePaletteKey key;
    uint64_t revision, bad[4];
    int valid;
} PsxCoveragePalette;

typedef struct {
    uint16_t words[PSX_COVERAGE_WORDS_W * PSX_COVERAGE_WORDS_H];
    PsxCoverageTile tiles[PSX_COVERAGE_TILES_X * PSX_COVERAGE_TILES_Y];
    PsxCoverageEntry entries[PSX_COVERAGE_CACHE];
    PsxCoveragePalette palettes[PSX_COVERAGE_PALETTES];
    uint64_t revision;
} PsxDepthCoverage;

static inline void psx_depth_coverage_reset(PsxDepthCoverage *coverage) {
    memset(coverage, 0, sizeof(*coverage));
}

static inline PsxCoverageTile *psx_coverage_tile(PsxDepthCoverage *coverage, int tx, int ty) {
    return &coverage->tiles[(ty & (PSX_COVERAGE_TILES_Y - 1)) * PSX_COVERAGE_TILES_X +
                            (tx & (PSX_COVERAGE_TILES_X - 1))];
}

static inline int psx_coverage_rect(int *x, int *y, int *w, int *h) {
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x >= PSX_COVERAGE_WORDS_W || *y >= PSX_COVERAGE_WORDS_H) return 0;
    if (*w > PSX_COVERAGE_WORDS_W - *x) *w = PSX_COVERAGE_WORDS_W - *x;
    if (*h > PSX_COVERAGE_WORDS_H - *y) *h = PSX_COVERAGE_WORDS_H - *y;
    return *w > 0 && *h > 0;
}

/* Store only words actually transferred into the raw GPU mirror, not a speculative CPU VRAM view. */
static inline void psx_depth_coverage_upload(PsxDepthCoverage *coverage, const uint16_t *vram, int stride,
                                             int x, int y, int w, int h) {
    if (!vram || stride < PSX_COVERAGE_WORDS_W || !psx_coverage_rect(&x,&y,&w,&h)) return;
    const uint64_t revision = ++coverage->revision;
    for(int row=y;row<y+h;++row)
        memcpy(coverage->words+(size_t)row*PSX_COVERAGE_WORDS_W+x,
               vram+(size_t)row*stride+x,(size_t)w*sizeof(uint16_t));
    for (int ty = y / PSX_COVERAGE_TILE; ty <= (y+h-1) / PSX_COVERAGE_TILE; ++ty) {
        const int top = ty*PSX_COVERAGE_TILE;
        const int first_y = y > top ? y : top;
        const int last_y = y+h < top+PSX_COVERAGE_TILE ? y+h : top+PSX_COVERAGE_TILE;
        for (int tx = x / PSX_COVERAGE_TILE; tx <= (x+w-1) / PSX_COVERAGE_TILE; ++tx) {
            const int left = tx*PSX_COVERAGE_TILE;
            const int first_x = x > left ? x : left;
            const int last_x = x+w < left+PSX_COVERAGE_TILE ? x+w : left+PSX_COVERAGE_TILE;
            PsxCoverageTile *tile = psx_coverage_tile(coverage,tx,ty);
            const int local_x = first_x-left, count = last_x-first_x;
            const uint16_t mask = (uint16_t)(((UINT32_C(1)<<count)-1u)<<local_x);
            if(mask==UINT16_MAX && first_y==top && last_y==top+PSX_COVERAGE_TILE)
                memset(tile->known,0xFF,sizeof(tile->known));
            else for(int row=first_y;row<last_y;++row)tile->known[row-top] |= mask;
            tile->revision = revision;
            tile->summary = 0;
        }
    }
}

/* GPU-derived raw pixels are unknown until a later upload or native readback proves them again. */
static inline void psx_depth_coverage_invalidate(PsxDepthCoverage *coverage, int x, int y, int w, int h) {
    if (!psx_coverage_rect(&x,&y,&w,&h)) return;
    const uint64_t revision = ++coverage->revision;
    for (int ty=y/PSX_COVERAGE_TILE;ty<=(y+h-1)/PSX_COVERAGE_TILE;++ty)
        for (int tx=x/PSX_COVERAGE_TILE;tx<=(x+w-1)/PSX_COVERAGE_TILE;++tx) {
            PsxCoverageTile *tile=psx_coverage_tile(coverage,tx,ty);
            memset(tile->known,0,sizeof(tile->known));
            tile->revision=revision;
            tile->summary=0;
        }
}

static inline int psx_coverage_word(PsxDepthCoverage *coverage, int x, int y, uint16_t *word) {
    x &= PSX_COVERAGE_WORDS_W-1; y &= PSX_COVERAGE_WORDS_H-1;
    PsxCoverageTile *tile=psx_coverage_tile(coverage,x/PSX_COVERAGE_TILE,y/PSX_COVERAGE_TILE);
    const int local_x=x&(PSX_COVERAGE_TILE-1), local_y=y&(PSX_COVERAGE_TILE-1);
    if (!(tile->known[local_y]&(1u<<local_x))) return 0;
    *word=coverage->words[(size_t)y*PSX_COVERAGE_WORDS_W+x];
    return 1;
}

/* An unknown word ends the proof. An odd width may conservatively include the next texel. */
static inline int psx_coverage_blank_rows8(PsxDepthCoverage *coverage,int tx,int ty,int cx,int cy,int width,int height) {
    uint16_t word;
    if (width<1 || width>256 || height<1 || height>256 || !psx_coverage_word(coverage,cx,cy,&word) || word) return 0;
    const int words=(width+1)/2;
    for (int row=0;row<height-1;++row)
        for (int x=0;x<words;++x)
            if (!psx_coverage_word(coverage,tx+x,ty+row,&word) || word) return row;
    return height-1;
}

static inline int psx_coverage_summary(PsxDepthCoverage *coverage,PsxCoverageTile *tile,int tx,int ty) {
    if (tile->summary) return tile->summary==1;
    for(int row=0;row<PSX_COVERAGE_TILE;++row)
        if(tile->known[row]!=UINT16_MAX){tile->summary=2;return 0;}
    memset(tile->indices8,0,sizeof(tile->indices8));
    tile->indices4=0;tile->nonzero=tile->non_stp=1;
    const int x=(tx&(PSX_COVERAGE_TILES_X-1))*PSX_COVERAGE_TILE;
    const int y=(ty&(PSX_COVERAGE_TILES_Y-1))*PSX_COVERAGE_TILE;
    for(int row=0;row<PSX_COVERAGE_TILE;++row)for(int col=0;col<PSX_COVERAGE_TILE;++col) {
        const uint16_t word=coverage->words[(size_t)(y+row)*PSX_COVERAGE_WORDS_W+x+col];
        tile->nonzero &= word!=0;
        tile->non_stp &= (word&0x8000u)==0;
        for(int shift=0;shift<16;shift+=4) tile->indices4 |= (uint16_t)(1u<<((word>>shift)&15u));
        const unsigned low=word&255u, high=word>>8;
        tile->indices8[low>>6] |= UINT64_C(1)<<(low&63u);
        tile->indices8[high>>6] |= UINT64_C(1)<<(high&63u);
    }
    tile->summary=1;
    return 1;
}

static inline uint64_t psx_coverage_revision(PsxDepthCoverage *coverage,int left,int top,int right,int bottom) {
    uint64_t revision=0;
    for(int ty=top/PSX_COVERAGE_TILE;ty<=bottom/PSX_COVERAGE_TILE;++ty)
        for(int tx=left/PSX_COVERAGE_TILE;tx<=right/PSX_COVERAGE_TILE;++tx) {
            const uint64_t tile_revision=psx_coverage_tile(coverage,tx,ty)->revision;
            if(tile_revision>revision)revision=tile_revision;
        }
    return revision;
}

static inline unsigned psx_coverage_hash(const uint16_t *fields,size_t count) {
    unsigned hash=UINT32_C(2166136261);
    for(size_t i=0;i<count;++i)hash=(hash^fields[i])*UINT32_C(16777619);
    return hash;
}

static inline const uint64_t *psx_coverage_bad_palette(PsxDepthCoverage *coverage,
                                                       const PsxCoveragePaletteKey *key,uint64_t revision) {
    const uint16_t fields[]={key->x,key->y,key->rows,key->depth,key->non_stp};
    PsxCoveragePalette *entry=&coverage->palettes[psx_coverage_hash(fields,sizeof(fields)/sizeof(fields[0])) &
                                                  (PSX_COVERAGE_PALETTES-1)];
    if (entry->valid && entry->revision==revision && !memcmp(&entry->key,key,sizeof(*key))) return entry->bad;
    entry->key=*key;entry->revision=revision;entry->valid=1;
    memset(entry->bad,0,sizeof(entry->bad));
    const int count=key->depth==0?16:256;
    for(int index=0;index<count;++index) {
        for(int row=0;row<key->rows;++row) {
            uint16_t word;
            if(!psx_coverage_word(coverage,key->x+index,key->y+row,&word) ||
               word==0 || (key->non_stp && (word&0x8000u))) {
                entry->bad[index>>6] |= UINT64_C(1)<<(index&63);
                break;
            }
        }
    }
    return entry->bad;
}

static inline int psx_coverage_test_uncached(PsxDepthCoverage *coverage,const PsxCoverageKey *key,
                                            int left,int top,int right,int bottom,uint64_t palette_revision) {
    const uint64_t *bad=NULL;
    if(key->depth<2) {
        const PsxCoveragePaletteKey palette={key->cx,key->cy,key->rows,key->depth,key->non_stp};
        bad=psx_coverage_bad_palette(coverage,&palette,palette_revision);
        if(!(bad[0]|bad[1]|bad[2]|bad[3]))return 1; /* Every possible index in every row is opaque. */
    }
    for(int ty=top/PSX_COVERAGE_TILE;ty<=bottom/PSX_COVERAGE_TILE;++ty) {
        for(int tx=left/PSX_COVERAGE_TILE;tx<=right/PSX_COVERAGE_TILE;++tx) {
            PsxCoverageTile *tile=psx_coverage_tile(coverage,tx,ty);
            if(!psx_coverage_summary(coverage,tile,tx,ty))return 0;
            if(key->depth==0) {
                if((uint64_t)tile->indices4&bad[0])return 0;
            } else if(key->depth==1) {
                for(int i=0;i<4;++i)if(tile->indices8[i]&bad[i])return 0;
            } else if(!tile->nonzero || (key->non_stp && !tile->non_stp))return 0;
        }
    }
    return 1;
}

/* A tile superset of the sampled rectangle and every possible fade CLUT row must be covered. */
static inline int psx_depth_coverage_test(PsxDepthCoverage *coverage, const PsxCoverageKey *key) {
    if(key->depth>2 || key->tx>=PSX_COVERAGE_WORDS_W || key->ty>=PSX_COVERAGE_WORDS_H ||
       key->cx>=PSX_COVERAGE_WORDS_W || key->cy>=PSX_COVERAGE_WORDS_H || !key->rows ||
       key->rows>PSX_COVERAGE_WORDS_H || key->u0>key->u1 || key->v0>key->v1 ||
       key->u1>255 || key->v1>255)return 0;
    const uint16_t fields[]={key->tx,key->ty,key->cx,key->cy,key->u0,key->v0,key->u1,key->v1,
                             key->depth,key->rows,key->non_stp};
    PsxCoverageEntry *entry=&coverage->entries[psx_coverage_hash(fields,sizeof(fields)/sizeof(fields[0])) &
                                               (PSX_COVERAGE_CACHE-1)];
    const int matching=entry->valid && !memcmp(&entry->key,key,sizeof(*key));
    if(matching && entry->checked_at==coverage->revision)return entry->covered;
    const int divisor=key->depth==0?4:key->depth==1?2:1;
    const int left=key->tx+key->u0/divisor,right=key->tx+key->u1/divisor;
    const int top=key->ty+key->v0,bottom=key->ty+key->v1;
    const uint64_t texture_revision=psx_coverage_revision(coverage,left,top,right,bottom);
    const uint64_t palette_revision=key->depth<2?
        psx_coverage_revision(coverage,key->cx,key->cy,key->cx+(key->depth==0?15:255),key->cy+key->rows-1):0;
    const uint64_t revision=texture_revision>palette_revision?texture_revision:palette_revision;
    entry->checked_at=coverage->revision;
    if(matching && entry->revision==revision)return entry->covered;
    entry->key=*key;entry->revision=revision;entry->valid=1;
    entry->covered=psx_coverage_test_uncached(coverage,key,left,top,right,bottom,palette_revision);
    return entry->covered;
}

#endif
