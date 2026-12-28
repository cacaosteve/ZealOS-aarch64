#pragma once
#include <stddef.h>
#include <stdint.h>
#include "config.h"
/* Root plus twelve guest task slots, with dedicated executive and system
 * slots. The framebuffer reserves one further slot for its shell. */
typedef void (*zc_output_fn)(const char *);
/* A native-session key source returns one MESSAGE_KEY_DOWN/UP event, or zero.
 * reset discards shell-era device events before a guest call takes input. */
typedef int (*zc_key_event_fn)(uint8_t *type, uint64_t *arg1, uint64_t *arg2);
typedef void (*zc_key_reset_fn)(void);
void zc_set_key_reader(zc_key_event_fn read, zc_key_reset_fn reset);
/* Return 0 and file length; return -3 for a tombstone masking a bundled file.
 * A NULL destination asks for the length only. */
typedef int (*zc_source_read_fn)(const char *name, char *dst, size_t cap, size_t *length);
void zc_set_source_reader(zc_source_read_fn read);
typedef int (*zc_source_write_fn)(const char *name, const char *src, size_t length);
void zc_set_source_writer(zc_source_write_fn write);
/* Normal ZealOS FileWrite path. Returns the allocated RedSea cluster on
 * success (matching the guest API), or a negative value on failure. */
typedef int64_t (*zc_file_write_fn)(const char *name, const char *src,
                                    size_t length, uint64_t datetime,
                                    uint16_t attributes);
void zc_set_file_writer(zc_file_write_fn write);
/* A mounted writable filesystem may provide the durable FileDel path. */
typedef int (*zc_file_delete_fn)(const char *name, int allow_directory);
void zc_set_file_deleter(zc_file_delete_fn delete_file);
/* Absolute PCI VirtIO block device; zero capacity means unavailable. */
uint64_t zc_raw_disk_sectors(void);
int zc_raw_disk_read(void *dst, uint64_t sector, uint64_t count);
int zc_raw_disk_write(const void *src, uint64_t sector, uint64_t count);
int zc_raw_redsea_geometry(uint64_t *base, uint64_t *sectors);
/* Read-only PCI configuration access for the stock PCI reporting modules. */
uint16_t zc_pci_bus_count(void);
uint32_t zc_pci_config_read32(uint32_t bus, uint32_t device,
                              uint32_t function, uint32_t offset);
/* Actual boot module media, from Limine (generic disk/optical/TFTP). */
void zc_set_boot_media(uint32_t media_type);
/* UTC boot epoch, or -1 when unavailable, paired with its counter sample. */
void zc_set_boot_time(int64_t timestamp, uint64_t counter);
/* Project Limine's handoff map to pinned ZealOS MEM_E801/MEM_E820 views. */
struct zeal_handoff;
int zc_set_boot_memory_map(const struct zeal_handoff *handoff);
/* Read-only source archive. The bytes must stay alive for the session. */
void zc_init(const void *archive, size_t size, zc_output_fn output);
/* Emit bounded source/statement breadcrumbs only during the opt-in stock
 * StartOS execution probe. */
void zc_set_stock_startos_probe_trace(int enabled);
/* Load the pinned ZealOS kernel/window/graphics source for normal UTM boot. */
int zc_start_graphics(void);
/* Start the loaded upstream WinMgrTask once, leaving the bootstrap shell active. */
int zc_start_winmgr(void);
int zc_source_winmgr_active(void);
/* Load the upstream DolDoc terminal and show its interactive GUI task. */
int zc_start_gui_terminal(void);
int zc_start_home_startup(void);
int zc_stop_gui_terminal(void);
int zc_gui_terminal_active(void);
/* Stop source-backed windows before discarding their compiler/session state. */
int zc_reset_session(void);
/* Stop that task and resume bootstrap-owned framebuffer refreshes. */
int zc_stop_winmgr(void);
/* Load and run the interactive source-backed two-window UTM fixture. */
int zc_start_window_demo(void);
/* Stop the fixture windows and return to the bootstrap shell display. */
int zc_stop_window_demo(void);
/* True only while the interactive two-window fixture owns guest tasks. */
int zc_window_demo_active(void);
int zc_load(const char *path);
int zc_exec(const char *source);
int zc_call(const char *name, int64_t *result);
/* Give one cooperative guest task an opportunity to run while the shell idles. */
void zc_idle_step(void);
/* Best-effort name for a PC in the current session's generated code arena. */
const char *zc_debug_function_for_pc(uintptr_t pc, uintptr_t *offset);
const char *zc_debug_active_source(uint64_t *line);
/* Packed absolute tablet sample for ZealC window-control polling, or -1. */
int64_t zc_tablet_sample(void);
/* True while a live child owns input; the shell must not read device keys. */
int zc_focus_owns_input(void);
int zc_selftest(void);
void zc_status(void);
uint64_t zc_pi4_audio_debug(unsigned index);
int zc_virtio_keyboard_ready(void);
uint64_t zc_virtio_keyboard_event_count(void);
uint16_t zc_virtio_keyboard_last_code(void);
uint32_t zc_virtio_keyboard_last_value(void);
/* Optional VirtIO PCM output; tone 0 silences the stream. */
void zc_virtio_sound_set_tone(int8_t ona);
void zc_virtio_sound_beep(int8_t ona);
int zc_virtio_sound_beep_done(void);
void zc_virtio_sound_pump(void);
uint64_t zc_virtio_sound_max_pump_gap_us(void);
uint64_t zc_virtio_sound_submitted_frames(void);
int zc_sound_timer_enable(void);
void zc_sound_timer_disable(void);
uint64_t zc_sound_timer_irq_count(void);
uint64_t zc_sound_timer_total_irq_count(void);
uint64_t zc_vk_irq_count(void);
uint64_t zc_vk_irq_chords(void);
int zc_sound_timer_enabled(void);
uint64_t zc_sound_current_hz(void);
void zc_usb_status(void);
