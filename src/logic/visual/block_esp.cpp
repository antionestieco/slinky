// Block ESP - per-chunk line meshes of the "allowed_blocks" found around the
// player, rebuilt on demand and drawn with GL client-side arrays.
//   +0x48 tick, +0x98 enable/disable, +0xa8 render, +0x188 block update, +0x1e8 shutdown
#include "slinky/engine.h"
#include "slinky/newmod.h"

struct Vec3 { double x, y, z; };
struct Buf { void *p; unsigned long long n, cap; };
struct Mesh {                    // 0x50 bytes
    int cx, cz;                  // chunk coordinates
    unsigned long long a, b;     // +0x08
    Buf lines;                   // +0x18
    Buf verts;                   // +0x30 (16-byte vertices: xyz float + rgba)
    unsigned short *idx;         // +0x48
};
struct EvHook { char padding_00[8]; Ctx *ctx; void *ev; unsigned char on; };

extern "C" unsigned char block_esp_allowed_blocks_changed;     // allowed_blocks changed
extern "C" float block_esp_line_width_value;             // "line_width"
extern "C" float block_esp_block_render_limit_value;             // "block_render_limit"
extern "C" float block_esp_range_value;             // "range"
extern "C" unsigned char block_esp_should_limit_block_render;     // "should_limit_block_render"
extern "C" char block_esp_module_descriptor[];            // Block ESP module descriptor
struct MeshVec { unsigned long long size, cap; Mesh *data; };
extern "C" MeshVec block_esp_mesh_count_capacity;   // mesh count / capacity
extern "C" Mesh *block_esp_meshes;             // meshes
extern "C" unsigned char block_esp_rebuild_requested;     // rebuild requested
extern "C" unsigned long long id_table_count, id_table_capacity;
extern "C" void *id_table_entries;
extern "C" void *block_esp_block_scan_callback;             // block scan callback
extern "C" void (**ptr_to_pGlEnableClientState)(unsigned);                       // glEnableClientState
extern "C" void (**ptr_to_pGlDisableClientState)(unsigned);                       // glDisableClientState
extern "C" void (**ptr_to_pGlLineWidth)(float);                          // glLineWidth
extern "C" void (**ptr_to_pGlPushMatrix)();                               // glPushMatrix
extern "C" void (**ptr_to_pGlPopMatrix)();                               // glPopMatrix
extern "C" void (**ptr_to_pGlTranslatef)(float, float, float);            // glTranslatef
extern "C" void (**ptr_to_pGlVertexPointer)(int, unsigned, int, const void *);   // glVertexPointer
extern "C" void (**ptr_to_pGlColorPointer)(int, unsigned, int, const void *);   // glColorPointer
extern "C" void (**ptr_to_pGlDrawElements)(unsigned, unsigned long long, unsigned, const void *);  // glDrawElements
extern "C" const double block_esp_box_expand;     // 1/16
extern "C" const float factor_24_in_block_esp;      // limit scale
extern "C" const double half_in_block_esp;     // 0.5

FN(void, rebuild_block_esp_mesh, (Mesh *m));
FN(int, java_call_object_hash_code, (void *jvm, void *world));
FN(void, block_esp_queue_loaded_chunks, (Ctx *ctx));
FN(void, libc_free, (void *ptr));
FN(double, libc_hypot, (double x, double z));
FN(Vec3, vec3_sub, (Vec3 a, Vec3 b));
FN(void, equipment_event, (void *x));
FN(void, scan_16x16x16_chunk_section_searched, ());
FN(void, scan_16_bit_block_data, ());

static inline __attribute__((always_inline)) void clear_meshes() {
    for (unsigned long long i = 0; i < block_esp_mesh_count_capacity.size; i++) {
        Mesh *m = &block_esp_meshes[i];
        m->a = m->b = 0;
        libc_free(m->lines.p);
        m->lines.p = nullptr;
        m->lines.n = 0;
        m->lines.cap = 0;
        libc_free(m->verts.p);
        m->verts.p = nullptr;
        m->verts.n = 0;
        m->verts.cap = 0;
        libc_free(m->idx);
        m->idx = nullptr;
    }
    block_esp_mesh_count_capacity.size = block_esp_mesh_count_capacity.cap = 0;
    libc_free(block_esp_meshes);
    block_esp_meshes = nullptr;
}

// ---- OpenJade Bed Plates "Exposed Outline", beds only ----
// Source: JadeClient render/BedPlates.java (getAirLayerPositions / renderExposedLayerOutlines) and
// render/bedplates/BedPlateShapes.java (layer 1 of buildLayersForFacing). For every bed Block ESP already tracks
// (allowed_blocks contains the bed, id 26) the defence layer right around the bed is, per bed half: the cell past its
// end along the bed axis, the two cells beside it and the cell on top (8 cells). The air cells of that ring get a
// 1x1x1 outline in the exposed colour (line width 2, no depth test, alpha 0.35), but only while the air count is at
// most half the ring (Jade skips when air > count / 2), so a bare, undefended bed is not spammed.
// Refreshed every BED_REFRESH_TICKS ticks (block reads straight from the chunk section arrays inside one JNI local
// frame, no Java allocations, fixed-size result); the render pass only draws the cached boxes. Tick and render both
// run on the game thread.
struct BespColorSetting { const char *label; float r, g, b, saved_r, saved_g, saved_b; };
extern "C" BoolSetting block_esp_exposed_bed_outline;      // src/modules/visual/block_esp.cpp
extern "C" BespColorSetting block_esp_exposed_bed_color;
extern "C" void (**ptr_to_pGlColor4f)(float, float, float, float);
extern "C" void (**ptr_to_pGlDrawArrays)(unsigned, int, int);
FN(Vec3, java_get_entity_pos_x, (void *jvm, void *entity));
FN(jobject, java_world_get_chunk_from_chunk_coords, (Jvm *jvm, jobject world, int cx, int cz));
FN(jobject, java_get_chunk_storage_arrays, (Jvm *jvm, jobject chunk));
FN(jobject, java_get_id_b20, (Jvm *jvm, jobject sec));

// a chunk record of Block ESP (engine/modlib/block_search_scan.cpp BMesh / Blk); ent = id-table entry, key at +0x14
struct BespBlk { unsigned char x, y, z, padding_03, padding_04, padding_05, padding_06, padding_07; int *ent; };
struct BespMesh { int cx, cz; unsigned long long n, cap; BespBlk *b; char padding_20[0x30]; };
static_assert(sizeof(BespMesh) == 0x50, "block esp mesh record");

enum { BED_ID = 26, BED_MAX_BOXES = 256, BED_REFRESH_TICKS = 2 };
struct BedBox { int x, y, z; };
static BedBox bed_boxes[BED_MAX_BOXES];
static int bed_box_count;
static unsigned bed_tick;

static inline __attribute__((always_inline)) bool besp_outline_on() {
    return block_esp_exposed_bed_outline.value != 0;
}

// raw block value at (x, y, z): 1.8 = id << 4 | meta, 1.7 = id (lsb array); 0 = air (also unloaded chunk / empty section)
struct BedReader { Jvm *jvm; jobject world; const JNINativeInterface_ *t; int cx, cz; jobjectArray secs; bool have; bool wide; };
static unsigned bed_read(BedReader &r, int x, int y, int z) {
    if (y < 0 || y > 255) return 0;
    int cx = x >> 4, cz = z >> 4;
    JNIEnv *env = r.jvm->env;
    if (!r.have || cx != r.cx || cz != r.cz) {
        if (r.secs) r.t->DeleteLocalRef(env, r.secs);
        r.secs = nullptr;
        r.have = true;
        r.cx = cx;
        r.cz = cz;
        jobject chunk = java_world_get_chunk_from_chunk_coords(r.jvm, r.world, cx, cz);
        if (chunk) {
            r.secs = (jobjectArray)java_get_chunk_storage_arrays(r.jvm, chunk);
            r.t->DeleteLocalRef(env, chunk);
        }
        if (r.t->ExceptionCheck(env)) { r.t->ExceptionClear(env); r.secs = nullptr; }
    }
    if (!r.secs) return 0;
    jobject sec = r.t->GetObjectArrayElement(env, r.secs, y >> 4);
    if (!sec) return 0;
    jarray ids = (jarray)java_get_id_b20(r.jvm, sec);
    unsigned v = 0;
    if (ids) {
        int i = (y & 15) << 8 | (z & 15) << 4 | (x & 15);
        if (r.wide) {
            jchar c = 0;
            r.t->GetCharArrayRegion(env, ids, i, 1, &c);
            v = c;
        } else {
            jbyte b = 0;
            r.t->GetByteArrayRegion(env, ids, i, 1, &b);
            v = (unsigned char)b;
        }
        r.t->DeleteLocalRef(env, ids);
    }
    r.t->DeleteLocalRef(env, sec);
    if (r.t->ExceptionCheck(env)) { r.t->ExceptionClear(env); return 0; }
    return v;
}
static inline __attribute__((always_inline)) bool bed_is_bed(const BedReader &r, unsigned v) {
    return (r.wide ? v >> 4 : v) == BED_ID;
}

// layer 0 of BedPlateShapes for the bed (a, b = a + d): end cells, side cells, top cells
static void bed_layer_outline(BedReader &r, int ax, int ay, int az, int dx, int dz) {
    int bx = ax + dx, bz = az + dz;
    int px = dz, pz = dx;            // horizontal perpendicular of d
    const BedBox ring[8] = {
        {ax - dx, ay, az - dz}, {bx + dx, ay, bz + dz},
        {ax + px, ay, az + pz}, {ax - px, ay, az - pz},
        {bx + px, ay, bz + pz}, {bx - px, ay, bz - pz},
        {ax, ay + 1, az}, {bx, ay + 1, bz},
    };
    BedBox air[8];
    int n = 0;
    for (int i = 0; i < 8; i++)
        if (bed_read(r, ring[i].x, ring[i].y, ring[i].z) == 0) air[n++] = ring[i];
    if (n == 0 || n > 8 / 2) return;  // Jade: nothing open, or more than half the layer open
    for (int i = 0; i < n && bed_box_count < BED_MAX_BOXES; i++) bed_boxes[bed_box_count++] = air[i];
}

static void bed_refresh(Ctx *ctx) {
    bed_box_count = 0;
    Jvm *jvm = (Jvm *)ctx->jvm;
    if (!jvm || !jvm->env || !jvm->ids || !ctx->world || !ctx->player || !block_esp_mesh_count_capacity.size) return;
    JNIEnv *env = jvm->env;
    const JNINativeInterface_ *t = slinky_jni(env);
    if (!t || t->PushLocalFrame(env, 32) < 0) {
        if (t && t->ExceptionCheck(env)) t->ExceptionClear(env);
        return;
    }
    BedReader r = {jvm, (jobject)ctx->world, t, 0, 0, nullptr, false, jvm->ids->variant != 0};
    Vec3 me = java_get_entity_pos_x(jvm, ctx->player);
    double mcx = me.x * block_esp_box_expand, mcz = me.z * block_esp_box_expand;
    BespMesh *arr = (BespMesh *)block_esp_meshes;
    unsigned long long nm = block_esp_mesh_count_capacity.size;
    for (unsigned long long i = 0; i < nm && bed_box_count < BED_MAX_BOXES; i++) {
        BespMesh *m = &arr[i];
        // Block ESP's own range test (chunk centre distance, in chunks)
        if (libc_hypot(mcx - ((double)m->cx + half_in_block_esp), mcz - ((double)m->cz + half_in_block_esp)) > (double)block_esp_range_value)
            continue;
        for (unsigned long long k = 0; k < m->n; k++) {
            BespBlk *bk = &m->b[k];
            if (!bk->ent || bk->ent[5] != BED_ID) continue;
            int x = (m->cx << 4) + bk->x, y = bk->y, z = (m->cz << 4) + bk->z;
            int dx = 0, dz = 0;
            if (r.wide) {
                // BlockBed meta: facing in bits 0-1 (S, W, N, E), head flag in bit 3; walk from the foot only
                unsigned v = bed_read(r, x, y, z);
                if (!bed_is_bed(r, v) || (v & 8)) continue;
                static const signed char fdx[4] = {0, -1, 0, 1}, fdz[4] = {1, 0, -1, 0};
                dx = fdx[v & 3];
                dz = fdz[v & 3];
                if (!bed_is_bed(r, bed_read(r, x + dx, y, z + dz))) continue;
            } else {
                // the 1.7 id array has no metadata: pair with the only neighbouring bed half, once per pair
                static const signed char ndx[4] = {1, -1, 0, 0}, ndz[4] = {0, 0, 1, -1};
                int found = 0;
                for (int j = 0; j < 4; j++)
                    if (bed_is_bed(r, bed_read(r, x + ndx[j], y, z + ndz[j]))) { found++; dx = ndx[j]; dz = ndz[j]; }
                if (found != 1 || dx < 0 || dz < 0) continue;
            }
            bed_layer_outline(r, x, y, z, dx, dz);
        }
    }
    t->PopLocalFrame(env, nullptr);
}

// drawn after the meshes, with the render pass state (depth test, texture and lighting off, blend on)
static void bed_draw(Vec3 cam) {
    if (!bed_box_count || !besp_outline_on()) return;
    static const float edges[24 * 3] = {   // unit cube edges, GL_LINES
        0,0,0, 1,0,0,  1,0,0, 1,0,1,  1,0,1, 0,0,1,  0,0,1, 0,0,0,
        0,1,0, 1,1,0,  1,1,0, 1,1,1,  1,1,1, 0,1,1,  0,1,1, 0,1,0,
        0,0,0, 0,1,0,  1,0,0, 1,1,0,  1,0,1, 1,1,1,  0,0,1, 0,1,1,
    };
    (*ptr_to_pGlEnableClientState)(0x8074);
    (*ptr_to_pGlVertexPointer)(3, 0x1406, 0, edges);
    (*ptr_to_pGlLineWidth)(2.0f);
    (*ptr_to_pGlColor4f)(block_esp_exposed_bed_color.r, block_esp_exposed_bed_color.g, block_esp_exposed_bed_color.b, 0.35f);
    for (int i = 0; i < bed_box_count; i++) {
        (*ptr_to_pGlPushMatrix)();
        (*ptr_to_pGlTranslatef)((float)((double)bed_boxes[i].x - cam.x), (float)((double)bed_boxes[i].y - cam.y),
                                (float)((double)bed_boxes[i].z - cam.z));
        (*ptr_to_pGlDrawArrays)(1, 0, 24);
        (*ptr_to_pGlPopMatrix)();
    }
    (*ptr_to_pGlDisableClientState)(0x8074);
    (*ptr_to_pGlColor4f)(1.0f, 1.0f, 1.0f, 1.0f);
    (*ptr_to_pGlLineWidth)(1.0f);
}

extern "C" void block_esp_on_tick(Hook *hook) {
    Ctx *ctx = hook->ctx;
    if (ctx->in_game == 1 && block_esp_allowed_blocks_changed) {
        for (unsigned long long i = 0; i < block_esp_mesh_count_capacity.size; i++)
            rebuild_block_esp_mesh(&block_esp_meshes[i]);
        block_esp_allowed_blocks_changed = 0;
    }
    if (!ctx->world) {
        clear_meshes();
        bed_box_count = 0;
        return;
    }
    java_call_object_hash_code(ctx->jvm, ctx->world);
    if (block_esp_rebuild_requested == 1) {
        clear_meshes();
        block_esp_queue_loaded_chunks(ctx);
        block_esp_rebuild_requested = 0;
    }
    // in_game means Minecraft.inGameHasFocus: inventory and pause menus clear it, although
    // the world and the ordinary Block ESP mesh remain visible. This is world geometry, not input.
    if (!besp_outline_on() || !ctx->player)
        bed_box_count = 0;
    else if (bed_tick++ % BED_REFRESH_TICKS == 0)
        bed_refresh(ctx);
}

extern "C" void block_esp_on_toggle(EvHook *hook) {
    if (__builtin_expect(hook->ev == block_esp_module_descriptor, 1)) {
        if (hook->on) {
            Ctx *ctx = hook->ctx;
            block_esp_block_scan_callback = **(int **)ctx->jvm == 0 ? (void *)scan_16x16x16_chunk_section_searched : (void *)scan_16_bit_block_data;
            if (ctx->world) {
                block_esp_queue_loaded_chunks(ctx);
                return;
            }
        } else {
            clear_meshes();
            bed_box_count = 0;
        }
    }

}

extern "C" void block_esp_on_render_world(char *h) {
    if (!block_esp_mesh_count_capacity.size)
        return;
    void (**enable)(unsigned) = ptr_to_pGlEnableClientState;
    (*enable)(0x8074);
    (*enable)(0x8076);
    (*ptr_to_pGlLineWidth)(block_esp_line_width_value);
    unsigned long long lim = (unsigned long long)(block_esp_block_render_limit_value * factor_24_in_block_esp);
    unsigned long long limit = block_esp_should_limit_block_render ? lim : 0x1000;
    unsigned long long n = block_esp_mesh_count_capacity.size;
    if (n) {
        Vec3 *cam = (Vec3 *)(h + 8);
        double k = block_esp_box_expand;
        double cx = cam->x * k;
        double cz = k * cam->z;
        Mesh *arr = block_esp_meshes;
        float range = block_esp_range_value;
        void (**pop)() = ptr_to_pGlPopMatrix;
        double half = half_in_block_esp;
        for (unsigned long long i = 0; i < n; i++) {
            Mesh *m = &arr[i];
            double dx = cx - ((double)m->cx + half);
            double dz = cz - ((double)m->cz + half);
            if (libc_hypot(dx, dz) > (double)range)
                continue;
            (*ptr_to_pGlPushMatrix)();
            Vec3 o = {(double)(m->cx << 4), 0.0, (double)(m->cz << 4)};
            Vec3 r = vec3_sub(o, *cam);
            (*ptr_to_pGlTranslatef)((float)r.x, (float)r.y, (float)r.z);
            (*ptr_to_pGlVertexPointer)(3, 0x1406, 0x10, m->verts.p);
            (*ptr_to_pGlColorPointer)(3, 0x1401, 0x10, (char *)m->verts.p + 0xc);
            unsigned long long cnt = m->verts.n;
            (*ptr_to_pGlDrawElements)(1, limit < cnt ? limit : cnt, 0x1403, m->idx);
            (*pop)();
            arr = block_esp_meshes;
            range = block_esp_range_value;
            n = block_esp_mesh_count_capacity.size;
        }
    }
    void (**disable)(unsigned) = ptr_to_pGlDisableClientState;
    (*disable)(0x8074);
    (*disable)(0x8076);
    bed_draw(*(Vec3 *)(h + 8));
}

extern "C" void block_esp_on_world_change(char *h) {
    equipment_event(h + 8);
}

extern "C" void block_esp_on_shutdown(Hook *hook) {
    id_table_count = id_table_capacity = 0;
    libc_free(id_table_entries);
    id_table_entries = nullptr;
    clear_meshes();
    bed_box_count = 0;
}
