#include "ms/ms_app.h"
#include "ms_hal.h"
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#define MS_BARRIER() __asm__ volatile("" ::: "memory")
#else
#define MS_BARRIER() do {} while (0)
#endif

typedef struct {
    uint32_t base;
    uint32_t slot_size;
} ms_part_t;

static const ms_part_t k_parts[MS_SLOT_COUNT] = {
    { MS_FL_HOUSE_BASE, MS_FL_HOUSE_SLOT },
    { MS_FL_TECHNO_BASE, MS_FL_TECHNO_SLOT },
    { MS_FL_DNB_BASE, MS_FL_DNB_SLOT },
    { MS_FL_ACID_BASE, MS_FL_ACID_SLOT }
};

static bool part_read(ms_slot_id_t s, uint32_t slot, uint32_t off, void *dst, size_t len)
{
    if (slot >= 2u || !dst || off + len > k_parts[s].slot_size) return false;
    return ms_hal_flash_read(k_parts[s].base + slot * k_parts[s].slot_size + off, dst, len);
}

static bool part_erase(ms_slot_id_t s, uint32_t slot)
{
    if (slot >= 2u) return false;
    uint32_t addr = k_parts[s].base + slot * k_parts[s].slot_size;
    for (uint32_t off = 0u; off < k_parts[s].slot_size; off += 4096u) {
        if (!ms_hal_flash_erase4k(addr + off)) return false;
    }
    return true;
}

static bool part_write(ms_slot_id_t s, uint32_t slot, uint32_t off, const void *src, size_t len)
{
    if (slot >= 2u || !src || off + len > k_parts[s].slot_size) return false;
    return ms_hal_flash_write(k_parts[s].base + slot * k_parts[s].slot_size + off, src, len);
}

#define DEFINE_SLOT_IO(NAME, SLOT_ENUM) \
    static bool NAME##_read(uint32_t slot, uint32_t off, void *dst, size_t len) \
        { return part_read((SLOT_ENUM), slot, off, dst, len); } \
    static bool NAME##_erase(uint32_t slot) \
        { return part_erase((SLOT_ENUM), slot); } \
    static bool NAME##_write(uint32_t slot, uint32_t off, const void *src, size_t len) \
        { return part_write((SLOT_ENUM), slot, off, src, len); }

DEFINE_SLOT_IO(io_house, MS_SLOT_HOUSE)
DEFINE_SLOT_IO(io_techno, MS_SLOT_TECHNO)
DEFINE_SLOT_IO(io_dnb, MS_SLOT_DNB)
DEFINE_SLOT_IO(io_acid, MS_SLOT_ACID)

static uint32_t meta_crc(const ms_meta_t *m)
{
    return mhs_crc32(m, offsetof(ms_meta_t, crc32));
}

bool ms_app_meta_load(ms_meta_t *out_meta)
{
    if (!out_meta) return false;
    ms_meta_t m;
    if (!ms_hal_flash_read(MS_FL_META_BASE, &m, sizeof(m))) return false;
    if (m.magic != MS_META_MAGIC || m.version != MS_META_VERSION) return false;
    if (m.last_instrument >= MS_SLOT_COUNT) return false;
    if (m.crc32 != meta_crc(&m)) return false;
    *out_meta = m;
    return true;
}

bool ms_app_meta_save(const ms_meta_t *meta)
{
    if (!meta) return false;
    ms_meta_t m = *meta;
    m.magic = MS_META_MAGIC;
    m.version = MS_META_VERSION;
    if (m.last_instrument >= MS_SLOT_COUNT) m.last_instrument = 0u;
    m.crc32 = meta_crc(&m);
    if (!ms_hal_flash_erase4k(MS_FL_META_BASE)) return false;
    return ms_hal_flash_write(MS_FL_META_BASE, &m, sizeof(m));
}

static uint32_t active_dirty_token(const ms_app_t *app)
{
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: return app->eng.house.dirty_gen;
    case MS_SLOT_TECHNO: return app->eng.techno.dirty_gen;
    case MS_SLOT_DNB: return app->eng.dnb.dirty_gen;
    case MS_SLOT_ACID: return app->eng.acid.dirty_gen;
    default: return 0u;
    }
}

static bool active_is_playing(const ms_app_t *app)
{
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: return app->eng.house.seq.playing;
    case MS_SLOT_TECHNO: return app->eng.techno.seq.playing;
    case MS_SLOT_DNB: return app->eng.dnb.seq.playing;
    case MS_SLOT_ACID: return app->eng.acid.seq.playing;
    default: return false;
    }
}

static bool active_manual_save_req(ms_app_t *app)
{
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: return app->ui.house.manual_save_req;
    case MS_SLOT_TECHNO: return app->ui.techno.manual_save_req;
    case MS_SLOT_DNB: return app->ui.dnb.manual_save_req;
    case MS_SLOT_ACID: return app->ui.acid.manual_save_req;
    default: return false;
    }
}

static void clear_manual_save_req(ms_app_t *app)
{
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: app->ui.house.manual_save_req = false; app->ui.house.needs_full_redraw = true; break;
    case MS_SLOT_TECHNO: app->ui.techno.manual_save_req = false; app->ui.techno.needs_full_redraw = true; break;
    case MS_SLOT_DNB: app->ui.dnb.manual_save_req = false; app->ui.dnb.needs_full_redraw = true; break;
    case MS_SLOT_ACID: app->ui.acid.manual_save_req = false; app->ui.acid.needs_full_redraw = true; break;
    default: break;
    }
}

bool ms_app_save_active(ms_app_t *app)
{
    if (!app || app->mode != MS_MODE_APP) return false;
    bool ok = false;
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: {
        mhs_storage_io_t io = { io_house_read, io_house_erase, io_house_write, 2u };
        mhs_storage_result_t r = mhs_storage_save_ex(&io, &app->eng.house.project);
        ok = (r == MHS_STORE_OK || r == MHS_STORE_ERR_FOREIGN);
        break;
    }
    case MS_SLOT_TECHNO: {
        mtn_storage_io_t io = { io_techno_read, io_techno_erase, io_techno_write, 2u };
        mtn_storage_result_t r = mtn_storage_save_ex(&io, &app->eng.techno.project);
        ok = (r == MTN_STORE_OK || r == MTN_STORE_ERR_FOREIGN);
        break;
    }
    case MS_SLOT_DNB: {
        mnb_storage_io_t io = { io_dnb_read, io_dnb_erase, io_dnb_write, 2u };
        mnb_storage_result_t r = mnb_storage_save_ex(&io, &app->eng.dnb.project);
        ok = (r == MNB_STORE_OK || r == MNB_STORE_ERR_FOREIGN);
        break;
    }
    case MS_SLOT_ACID: {
        mna_storage_io_t io = { io_acid_read, io_acid_erase, io_acid_write, 2u };
        mna_storage_result_t r = mna_storage_save_ex(&io, &app->eng.acid.project);
        ok = (r == MNA_STORE_OK || r == MNA_STORE_ERR_FOREIGN);
        break;
    }
    default: break;
    }
    clear_manual_save_req(app);
    if (ok) app->saved_gen = active_dirty_token(app);
    return ok;
}

void ms_app_enter_launcher(ms_app_t *app)
{
    if (!app) return;
    ms_hal_audio_set_muted(true);
    MS_BARRIER();
    if (app->mode == MS_MODE_APP && active_dirty_token(app) != app->saved_gen) {
        (void)ms_app_save_active(app);
    }
    app->mode = MS_MODE_LAUNCHER;
    app->btn_home_down = false;
    app->btn_glo_down = false;
    app->combo_hold_ms = 0u;
    ms_launcher_init(&app->launcher, app->fb, (uint8_t)app->active_slot);
}

void ms_app_launch_slot(ms_app_t *app, ms_slot_id_t slot)
{
    if (!app || slot >= MS_SLOT_COUNT) return;
    ms_hal_audio_set_muted(true);
    MS_BARRIER();
    if (app->mode == MS_MODE_APP && active_dirty_token(app) != app->saved_gen) {
        (void)ms_app_save_active(app);
    }
    app->active_slot = slot;
    if (!app->meta_valid || app->meta.last_instrument != (uint8_t)slot) {
        app->meta.last_instrument = (uint8_t)slot;
        app->meta.boot_to_launcher = 1u;
        app->meta.seq_gen++;
        app->meta_valid = ms_app_meta_save(&app->meta);
    }
    memset(&app->eng, 0, sizeof(app->eng));
    memset(&app->ui, 0, sizeof(app->ui));

    switch (slot) {
    case MS_SLOT_HOUSE: {
        mhs_engine_init(&app->eng.house, app->sample_rate);
        mhs_storage_io_t io = { io_house_read, io_house_erase, io_house_write, 2u };
        if (mhs_storage_load(&io, &app->eng.house.project, NULL)) {
            mhs_analyze_harmony(&app->eng.house.project, &app->eng.house.harmony);
            mhs_engine_sync_params(&app->eng.house);
        }
        mhs_ui_init(&app->ui.house, app->fb);
        app->ui.house.page = MHS_PAGE_MIXER;
        app->ui.house.needs_full_redraw = true;
        break;
    }
    case MS_SLOT_TECHNO: {
        mtn_engine_init(&app->eng.techno, app->sample_rate);
        mtn_storage_io_t io = { io_techno_read, io_techno_erase, io_techno_write, 2u };
        if (mtn_storage_load(&io, &app->eng.techno.project, NULL)) {
            mtn_analyze_harmony(&app->eng.techno.project, &app->eng.techno.harmony);
            mtn_engine_sync_params(&app->eng.techno);
        }
        mtn_ui_init(&app->ui.techno, app->fb);
        app->ui.techno.page = MTN_PAGE_MIXER;
        app->ui.techno.needs_full_redraw = true;
        break;
    }
    case MS_SLOT_DNB: {
        mnb_engine_init(&app->eng.dnb, app->sample_rate);
        mnb_storage_io_t io = { io_dnb_read, io_dnb_erase, io_dnb_write, 2u };
        if (mnb_storage_load(&io, &app->eng.dnb.project, NULL)) {
            mnb_analyze_harmony(&app->eng.dnb.project, &app->eng.dnb.harmony);
            mnb_engine_sync_params(&app->eng.dnb);
        }
        mnb_ui_init(&app->ui.dnb, app->fb);
        app->ui.dnb.page = MNB_PAGE_MIXER;
        app->ui.dnb.needs_full_redraw = true;
        break;
    }
    case MS_SLOT_ACID: {
        mna_engine_init(&app->eng.acid, app->sample_rate);
        mna_storage_io_t io = { io_acid_read, io_acid_erase, io_acid_write, 2u };
        if (mna_storage_load(&io, &app->eng.acid.project, NULL)) {
            mna_analyze_harmony(&app->eng.acid.project, &app->eng.acid.harmony);
            mna_engine_sync_params(&app->eng.acid);
        }
        mna_ui_init(&app->ui.acid, app->fb);
        mna_ui_set_page(&app->ui.acid, MNA_PAGE_MIXER);
        break;
    }
    default: break;
    }

    app->saved_gen = active_dirty_token(app);
    app->last_edit_us = ms_hal_time_us();
    app->btn_home_down = false;
    app->btn_glo_down = false;
    app->combo_hold_ms = 0u;
    app->combo_fired = false;
    app->launcher.active = false;
    app->mode = MS_MODE_APP;
    MS_BARRIER();
    ms_hal_audio_set_muted(false);
}

void ms_app_init(ms_app_t *app, uint16_t *fb, uint32_t sample_rate)
{
    memset(app, 0, sizeof(*app));
    app->fb = fb;
    app->sample_rate = sample_rate;
    app->active_slot = (ms_slot_id_t)0;
    if (ms_app_meta_load(&app->meta)) {
        app->meta_valid = true;
        app->active_slot = (ms_slot_id_t)app->meta.last_instrument;
    } else {
        app->meta.magic = MS_META_MAGIC;
        app->meta.version = MS_META_VERSION;
        app->meta.last_instrument = 0u;
        app->meta.boot_to_launcher = 1u;
        app->meta.seq_gen = 1u;
        app->meta_valid = false;
    }
    ms_app_enter_launcher(app);
}

void ms_app_audio_process(ms_app_t *app, float *out_lr, uint32_t frames)
{
    if (!app || app->mode != MS_MODE_APP) {
        memset(out_lr, 0, (size_t)frames * 2u * sizeof(float));
        return;
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: mhs_engine_process(&app->eng.house, out_lr, frames); break;
    case MS_SLOT_TECHNO: mtn_engine_process(&app->eng.techno, out_lr, frames); break;
    case MS_SLOT_DNB: mnb_engine_process(&app->eng.dnb, out_lr, frames); break;
    case MS_SLOT_ACID: mna_engine_process(&app->eng.acid, out_lr, frames); break;
    default: memset(out_lr, 0, (size_t)frames * 2u * sizeof(float)); break;
    }
}

void ms_app_service(ms_app_t *app, uint32_t dt_ms, uint32_t now_us)
{
    if (!app) return;
    if (app->mode == MS_MODE_LAUNCHER) {
        ms_launcher_service(&app->launcher, dt_ms);
        return;
    }
    if (app->btn_home_down && app->btn_glo_down && !app->combo_fired) {
        app->combo_hold_ms += dt_ms;
        if (app->combo_hold_ms >= 500u) {
            app->combo_fired = true;
            ms_app_enter_launcher(app);
            return;
        }
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: mhs_ui_service(&app->ui.house, &app->eng.house, dt_ms); break;
    case MS_SLOT_TECHNO: mtn_ui_service(&app->ui.techno, &app->eng.techno, dt_ms); break;
    case MS_SLOT_DNB: mnb_ui_service(&app->ui.dnb, &app->eng.dnb, dt_ms); break;
    case MS_SLOT_ACID: mna_ui_service(&app->ui.acid, &app->eng.acid, dt_ms); break;
    default: break;
    }
    uint32_t cur_gen = active_dirty_token(app);
    if (cur_gen != app->saved_gen && app->last_edit_us == 0u) app->last_edit_us = now_us;
    if (active_manual_save_req(app) ||
        (!active_is_playing(app) && cur_gen != app->saved_gen && (now_us - app->last_edit_us >= 2000000u))) {
        (void)ms_app_save_active(app);
        app->last_edit_us = now_us;
    }
}

void ms_app_on_button(ms_app_t *app, uint16_t btn_id, bool pressed)
{
    if (!app) return;
    if (btn_id == 8u) {
        app->btn_home_down = pressed;
        if (!pressed) { app->combo_hold_ms = 0u; app->combo_fired = false; }
    } else if (btn_id == 7u) {
        app->btn_glo_down = pressed;
        if (!pressed) { app->combo_hold_ms = 0u; app->combo_fired = false; }
    }
    if (app->btn_home_down && app->btn_glo_down && pressed) {
        app->combo_hold_ms = 0u;
        app->combo_fired = false;
    }
    if (app->mode == MS_MODE_LAUNCHER) {
        if (!pressed) return;
        if (btn_id == 12u || btn_id == 8u || btn_id == 1u || btn_id == 13u) {
            ms_app_launch_slot(app, (ms_slot_id_t)app->launcher.selected);
            return;
        }
        if (btn_id >= 3u && btn_id <= 6u) {
            uint8_t idx = (uint8_t)(btn_id - 3u);
            if (idx < MS_SLOT_COUNT) {
                if (app->launcher.selected == idx) ms_app_launch_slot(app, (ms_slot_id_t)idx);
                else { app->launcher.selected = idx; app->launcher.needs_redraw = true; }
            }
        }
        return;
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: mhs_ui_on_button(&app->ui.house, &app->eng.house, btn_id, pressed); break;
    case MS_SLOT_TECHNO: mtn_ui_on_button(&app->ui.techno, &app->eng.techno, btn_id, pressed); break;
    case MS_SLOT_DNB: mnb_ui_on_button(&app->ui.dnb, &app->eng.dnb, btn_id, pressed); break;
    case MS_SLOT_ACID: mna_ui_on_button(&app->ui.acid, &app->eng.acid, btn_id, pressed); break;
    default: break;
    }
    app->last_edit_us = ms_hal_time_us();
}

void ms_app_on_key(ms_app_t *app, uint16_t key_id, bool pressed)
{
    if (!app) return;
    if (app->mode == MS_MODE_LAUNCHER) {
        if (pressed && key_id < MS_SLOT_COUNT) ms_app_launch_slot(app, (ms_slot_id_t)key_id);
        return;
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: mhs_ui_on_key(&app->ui.house, &app->eng.house, key_id, pressed); break;
    case MS_SLOT_TECHNO: mtn_ui_on_key(&app->ui.techno, &app->eng.techno, key_id, pressed); break;
    case MS_SLOT_DNB: mnb_ui_on_key(&app->ui.dnb, &app->eng.dnb, key_id, pressed); break;
    case MS_SLOT_ACID: mna_ui_on_key(&app->ui.acid, &app->eng.acid, key_id, pressed); break;
    default: break;
    }
    app->last_edit_us = ms_hal_time_us();
}

void ms_app_on_encoder(ms_app_t *app, uint16_t enc_id, int16_t delta)
{
    if (!app || delta == 0) return;
    if (app->mode == MS_MODE_LAUNCHER) {
        int32_t s = (int32_t)app->launcher.selected + ((delta > 0) ? 1 : -1);
        while (s < 0) s += (int32_t)MS_SLOT_COUNT;
        app->launcher.selected = (uint8_t)(s % (int32_t)MS_SLOT_COUNT);
        app->launcher.needs_redraw = true;
        return;
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: mhs_ui_on_encoder(&app->ui.house, &app->eng.house, enc_id, delta); break;
    case MS_SLOT_TECHNO: mtn_ui_on_encoder(&app->ui.techno, &app->eng.techno, enc_id, delta); break;
    case MS_SLOT_DNB: mnb_ui_on_encoder(&app->ui.dnb, &app->eng.dnb, enc_id, delta); break;
    case MS_SLOT_ACID: mna_ui_on_encoder(&app->ui.acid, &app->eng.acid, enc_id, delta); break;
    default: break;
    }
    app->last_edit_us = ms_hal_time_us();
}

void ms_app_on_midi_byte(ms_app_t *app, uint8_t byte)
{
    if (!app || app->mode != MS_MODE_APP) return;
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: (void)mhs_engine_post_midi_byte(&app->eng.house, byte); break;
    case MS_SLOT_TECHNO: (void)mtn_engine_post_midi_byte(&app->eng.techno, byte); break;
    case MS_SLOT_DNB: (void)mnb_engine_post_midi_byte(&app->eng.dnb, byte); break;
    case MS_SLOT_ACID: (void)mna_engine_post_midi_byte(&app->eng.acid, byte); break;
    default: break;
    }
}

void ms_app_on_midi_panic(ms_app_t *app)
{
    if (!app || app->mode != MS_MODE_APP) return;
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: (void)mhs_engine_post_panic(&app->eng.house); break;
    case MS_SLOT_TECHNO: (void)mtn_engine_post_panic(&app->eng.techno); break;
    case MS_SLOT_DNB: (void)mnb_engine_post_panic(&app->eng.dnb); break;
    case MS_SLOT_ACID: (void)mna_engine_post_midi_panic(&app->eng.acid); break;
    default: break;
    }
}

size_t ms_app_pop_midi_tx(ms_app_t *app, uint8_t *buf, size_t cap)
{
    if (!app || app->mode != MS_MODE_APP) return 0u;
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: return mhs_engine_pop_midi_tx(&app->eng.house, buf, cap);
    case MS_SLOT_TECHNO: return mtn_engine_pop_midi_tx(&app->eng.techno, buf, cap);
    case MS_SLOT_DNB: return mnb_engine_pop_midi_tx(&app->eng.dnb, buf, cap);
    case MS_SLOT_ACID: return mna_engine_pop_midi_tx(&app->eng.acid, buf, cap);
    default: return 0u;
    }
}

void ms_app_update_leds(const ms_app_t *app)
{
    if (!app) return;
    if (app->mode == MS_MODE_LAUNCHER) {
        for (uint16_t b = 0u; b < 14u; ++b) {
            uint8_t lvl = (b == 12u || b == 8u) ? 3u : 1u;
            ms_hal_led_set_level(b, lvl);
        }
        for (uint16_t k = 0u; k < 27u; ++k) {
            uint8_t lvl = (k < MS_SLOT_COUNT) ? ((k == app->launcher.selected) ? 3u : 1u) : 0u;
            ms_hal_led_set_level((uint16_t)(14u + k), lvl);
        }
        return;
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE:
        for (uint16_t b = 0u; b < 14u; ++b) ms_hal_led_set_level(b, mhs_ui_btn_led(&app->ui.house, &app->eng.house, b));
        for (uint16_t k = 0u; k < 27u; ++k) ms_hal_led_set_level((uint16_t)(14u + k), mhs_ui_key_led(&app->ui.house, &app->eng.house, k));
        break;
    case MS_SLOT_TECHNO:
        for (uint16_t b = 0u; b < 14u; ++b) ms_hal_led_set_level(b, mtn_ui_btn_led(&app->ui.techno, &app->eng.techno, b));
        for (uint16_t k = 0u; k < 27u; ++k) ms_hal_led_set_level((uint16_t)(14u + k), mtn_ui_key_led(&app->ui.techno, &app->eng.techno, k));
        break;
    case MS_SLOT_DNB:
        for (uint16_t b = 0u; b < 14u; ++b) ms_hal_led_set_level(b, mnb_ui_btn_led(&app->ui.dnb, &app->eng.dnb, b));
        for (uint16_t k = 0u; k < 27u; ++k) ms_hal_led_set_level((uint16_t)(14u + k), mnb_ui_key_led(&app->ui.dnb, &app->eng.dnb, k));
        break;
    case MS_SLOT_ACID:
        for (uint16_t b = 0u; b < 14u; ++b) ms_hal_led_set_level(b, mna_ui_btn_led(&app->ui.acid, &app->eng.acid, b));
        for (uint16_t k = 0u; k < 27u; ++k) ms_hal_led_set_level((uint16_t)(14u + k), mna_ui_key_led(&app->ui.acid, &app->eng.acid, k));
        break;
    default: break;
    }
}

bool ms_app_render(ms_app_t *app, uint16_t *dx0, uint16_t *dy0, uint16_t *dw, uint16_t *dh)
{
    if (!app) return false;
    if (app->mode == MS_MODE_LAUNCHER) {
        ms_launcher_render(&app->launcher, &app->meta);
        if (!app->launcher.dirty) return false;
        *dx0 = 0u; *dy0 = 0u; *dw = MS_DISP_W; *dh = MS_DISP_H;
        app->launcher.dirty = false;
        return true;
    }
    switch (app->active_slot) {
    case MS_SLOT_HOUSE:
        mhs_ui_render(&app->ui.house, &app->eng.house);
        if (!app->ui.house.gfx.dirty) return false;
        *dx0 = app->ui.house.gfx.dx0; *dy0 = app->ui.house.gfx.dy0;
        *dw = (uint16_t)(app->ui.house.gfx.dx1 - app->ui.house.gfx.dx0);
        *dh = (uint16_t)(app->ui.house.gfx.dy1 - app->ui.house.gfx.dy0);
        mhs_gfx_clear_dirty(&app->ui.house.gfx);
        return true;
    case MS_SLOT_TECHNO:
        mtn_ui_render(&app->ui.techno, &app->eng.techno);
        if (!app->ui.techno.gfx.dirty) return false;
        *dx0 = app->ui.techno.gfx.dx0; *dy0 = app->ui.techno.gfx.dy0;
        *dw = (uint16_t)(app->ui.techno.gfx.dx1 - app->ui.techno.gfx.dx0);
        *dh = (uint16_t)(app->ui.techno.gfx.dy1 - app->ui.techno.gfx.dy0);
        mtn_gfx_clear_dirty(&app->ui.techno.gfx);
        return true;
    case MS_SLOT_DNB:
        mnb_ui_render(&app->ui.dnb, &app->eng.dnb);
        if (!app->ui.dnb.gfx.dirty) return false;
        *dx0 = app->ui.dnb.gfx.dx0; *dy0 = app->ui.dnb.gfx.dy0;
        *dw = (uint16_t)(app->ui.dnb.gfx.dx1 - app->ui.dnb.gfx.dx0);
        *dh = (uint16_t)(app->ui.dnb.gfx.dy1 - app->ui.dnb.gfx.dy0);
        mnb_gfx_clear_dirty(&app->ui.dnb.gfx);
        return true;
    case MS_SLOT_ACID:
        mna_ui_render(&app->ui.acid, &app->eng.acid);
        if (!app->ui.acid.gfx.dirty) return false;
        *dx0 = app->ui.acid.gfx.dx0; *dy0 = app->ui.acid.gfx.dy0;
        *dw = (uint16_t)(app->ui.acid.gfx.dx1 - app->ui.acid.gfx.dx0);
        *dh = (uint16_t)(app->ui.acid.gfx.dy1 - app->ui.acid.gfx.dy0);
        mna_gfx_clear_dirty(&app->ui.acid.gfx);
        return true;
    default: return false;
    }
}

bool ms_app_is_screensaver(const ms_app_t *app)
{
    if (!app || app->mode != MS_MODE_APP) return false;
    switch (app->active_slot) {
    case MS_SLOT_HOUSE: return app->ui.house.page == MHS_PAGE_SCREENSAVER;
    case MS_SLOT_TECHNO: return app->ui.techno.page == MTN_PAGE_SCREENSAVER;
    case MS_SLOT_DNB: return app->ui.dnb.page == MNB_PAGE_SCREENSAVER;
    case MS_SLOT_ACID: return app->ui.acid.page == MNA_PAGE_SCREENSAVER;
    default: return false;
    }
}
