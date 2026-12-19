/* The field gives weather its own CLACT surface, shared by two tasks
 * during a transition. A character ID is an allocator slot, not a tile
 * index. Keep each task's live main OBJ byte range until it frees it. */
static const void *weather_surface;
static struct {
    const void *owner;
    unsigned start, size;
} weather_tiles[2];

void ctr_weather_surface(const void *surface)
{
    weather_surface = surface;
    memset(weather_tiles, 0, sizeof weather_tiles);
}

void ctr_weather_tiles(const void *owner, unsigned start, unsigned size)
{
    if (!owner) return;
    unsigned slot = 2;
    for (unsigned i=0; i<2; ++i) {
        if (weather_tiles[i].owner == owner) {
            slot = i;
            break;
        }
        if (!weather_tiles[i].owner) slot = i;
    }
    if (slot == 2) return;
    /* Release, failed registration or invalid VRAM handle. Address
     * zero is valid and so is character slot zero. */
    if (!size || start >= 0x40000u || size > 0x40000u - start) {
        weather_tiles[slot].owner = NULL;
        weather_tiles[slot].size = 0;
        return;
    }
    weather_tiles[slot].owner = owner;
    weather_tiles[slot].start = start;
    weather_tiles[slot].size = size;
}

int ctr_weather_active(void)
{
    return (weather_tiles[0].size || weather_tiles[1].size) &&
           eidos3ds_wide && bw_overlay_is_loaded(21);
}

/* Extend only the culling bounds. Changing the actual surface origin
 * would also move the OAM coordinates of every drop in the center. */
int ctr_weather_margin(const void *surface)
{
    return surface == weather_surface && surface && ctr_weather_active()
        ? CTR_BORDER * 4096 : 0;
}

int ctr_weather_sprite(unsigned dc, unsigned attr2)
{
    if (!(dc & 0x10u) || !ctr_weather_active()) return 0;
    unsigned addr = (attr2 & 0x3ffu) << (5 + ((dc >> 20) & 3u));
    for (unsigned i=0; i<2; ++i)
        if (addr - weather_tiles[i].start < weather_tiles[i].size) return 1;
    return 0;
}
