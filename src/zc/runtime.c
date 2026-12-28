#include "runtime.h"
#include "../memory_map_compat.h"
#include "aiwn_except.h"
#include "aiwn_hash.h"
#include "aiwn_lexparser.h"
#include "aiwn_mem.h"
#include "../fb_font.h"
#include "font_std_data.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "doc_bytes.h"

int64_t TempleOS_CallNOnStack(uint64_t stack_top, void (*fptr)(),
                              int64_t argc, int64_t *argv);
extern int zeal_zss_entry_at(uint32_t index, char *name, size_t name_cap,
                             size_t *size_out);
extern int zeal_zss_delete(const char *name);
extern int zeal_zss_volume_stats(uint64_t *capacity_bytes,
                                 uint64_t *free_bytes);
extern uint64_t zeal_zss_catalog_revision(void);
extern int zeal_zss_writable(void);
extern int zc_virtio_net_ready(void);
extern int zc_virtio_net_mac(uint8_t *out);
extern int zc_virtio_net_send(const void *frame, uint32_t len);
extern int zc_virtio_net_recv(void *frame, uint32_t cap);

/* ZealOS KernelA.HH currently defines EXT_EXTS_NUM as five. Keep a stable
 * pointer/table pair for its kernel-owned function dispatch slots; guest
 * modules populate these slots as they load. */
static void *guest_ext_entries[5];
static void **guest_ext_table = guest_ext_entries;
static uint32_t guest_boot_source; /* BOOT_SRC_NULL until a boot handoff arrives. */
static uint16_t guest_sys_pci_buses;
static uint32_t guest_sys_pci_services;
static int64_t guest_boot_timestamp = -1;
static uint64_t guest_boot_counter;
/* The ARM64 platform has no x86 CMOS ports. Stock KDate still talks through
 * ports 0x70/0x71, so the runtime presents those two registers from Limine's
 * boot timestamp plus the architectural counter. */
static uint8_t guest_cmos_index;
static uint8_t guest_cmos_status_b = 0x04; /* Binary values, 24-hour mode. */
static uint8_t guest_cmos_shadow[16];
static uint16_t guest_cmos_shadow_valid;
static int64_t guest_cmos_epoch_adjust;
static uint16_t guest_mem_e801[2];
static struct zeal_mem_e820_compat guest_mem_e820[ZEAL_MEM_MAX + 1];
static uint64_t guest_mem_bios_total;
static int guest_mem_map_ready;
/* ARM64 uses the 4 KiB translation granule for its stage-1 page tables. */
static uint64_t guest_mem_page_size = 4096;
static uint64_t guest_arm64_translation_state[4];
void zc_set_boot_time(int64_t timestamp, uint64_t counter) {
    guest_boot_timestamp = timestamp;
    guest_boot_counter = counter;
}
void zc_set_boot_media(uint32_t media_type) {
    /* Pinned KernelA.HH: HARDDRIVE=3, DVD=4, RAM=2. No x86 boot-block
     * offset exists on the EFI path, so the high half remains zero. */
    guest_boot_source = media_type == 0 ? 3 : media_type == 1 ? 4 : media_type == 2 ? 2 : 0;
}

int zc_set_boot_memory_map(const struct zeal_handoff *handoff) {
    memset(guest_mem_e801, 0, sizeof(guest_mem_e801));
    memset(guest_mem_e820, 0, sizeof(guest_mem_e820));
    guest_mem_bios_total = 0;
    guest_mem_map_ready = zeal_mem_map_project(
        handoff, guest_mem_e820,
        sizeof(guest_mem_e820) / sizeof(guest_mem_e820[0]),
        guest_mem_e801, &guest_mem_bios_total);
    return guest_mem_map_ready;
}

static int64_t host_mem_bios_total(int64_t *args) {
    (void)args;
    return guest_mem_map_ready ? (int64_t)guest_mem_bios_total : 0;
}
#if defined(__aarch64__)
static void guest_arm64_capture_translation_state(void) {
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(guest_arm64_translation_state[0]));
    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(guest_arm64_translation_state[1]));
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(guest_arm64_translation_state[2]));
    __asm__ volatile("mrs %0, mair_el1" : "=r"(guest_arm64_translation_state[3]));
}
#else
static void guest_arm64_capture_translation_state(void) {
    memset(guest_arm64_translation_state, 0,
           sizeof(guest_arm64_translation_state));
}
#endif
static uint64_t guest_fb_addr, guest_fb_width, guest_fb_height, guest_fb_pitch;
static uint64_t guest_fb_bpp;
struct guest_video_mode { uint16_t width, height; };
static struct guest_video_mode guest_fb_modes[32];
static uint64_t guest_text_globals[16];
static uint64_t guest_palette_restore_fn;
/* The first graphics slice uses the kernel's compact 8x8 ASCII font as the
 * guest CTextGlobals.font table. Entries are U64 so unchanged ZealOS code can
 * index text.font[character] with its original ABI. */
static uint64_t guest_gr_font[256];
static uint64_t guest_gr_aux_font[256];
static uint64_t guest_gr_colors[256];
static int guest_gr_tables_ready;
/* KernelC.HH exposes the bit-reversal lookup used by God/Sprite helpers.
 * Keep the guest ABI as a pointer global while backing it with a host-owned
 * table initialized with the same bit order as Kernel/KMain.ZC. */
static uint8_t guest_rev_bits[256];
static uint8_t *guest_rev_bits_ptr = guest_rev_bits;
static int guest_rev_bits_ready;
static void *guest_fp_set_std_palette;
static void *guest_fp_update_ctrls;

extern void hc_fmt_f64_bits(char **dp, uint64_t bits, int prec);
extern void hc_fmt_f64_g_bits(char **dp, uint64_t bits, int prec, int uppercase);
extern uint64_t hc_builtin_exp(uint64_t xbits);
extern uint64_t hc_builtin_sqrt(uint64_t xbits);
extern uint64_t hc_builtin_cos(uint64_t xbits);
extern uint64_t hc_builtin_sin(uint64_t xbits);
extern uint64_t hc_builtin_arg(uint64_t xbits, uint64_t ybits);
extern uint64_t hc_builtin_wrap2(uint64_t angle_bits, uint64_t base_bits);

extern uint64_t zeal_fb_text_span(int64_t x, int64_t y, int64_t len,
                                  uint32_t attr, const void *data, int mode,
                                  int64_t left, int64_t right,
                                  int64_t top, int64_t bottom,
                                  uint32_t *text_base, int64_t stride);
extern uint64_t zeal_fb_text_cells_drawn(void);
extern int64_t zeal_fb_text_pixel(int64_t x, int64_t y);
extern int64_t zeal_fb_text_char(int64_t x, int64_t y, uint32_t cell,
                                 int allow_border, uint32_t left_right,
                                 uint32_t top_bottom, uint32_t *text_base,
                                 int64_t stride);
extern int64_t zeal_fb_text_fill(int64_t x, int64_t y, int64_t len,
                                 uint32_t attr, uint32_t left_right,
                                 uint32_t top_bottom, uint32_t *text_base,
                                 int64_t stride);
extern uint64_t zeal_fb_text_rect(int64_t left, int64_t right, int64_t top,
                                  int64_t bottom, uint32_t cell,
                                  uint32_t *text_base, int64_t stride);
extern uint64_t zeal_fb_text_flush(uint32_t *text_base, int64_t stride,
                                   int64_t rows);
extern uint64_t zeal_fb_text_flush_rect(uint32_t *text_base, int64_t stride,
                                        int64_t left, int64_t right,
                                        int64_t top, int64_t bottom);
extern uint64_t zeal_fb_graph_plot(int64_t x, int64_t y, uint32_t color,
                                   int64_t left, int64_t top,
                                   int64_t right, int64_t bottom,
                                   uint16_t task_z);
extern uint64_t zeal_fb_graph_color(uint32_t color);
extern void zeal_fb_graph_palette_set(const uint8_t *palette);
extern void zeal_fb_set_win_z_buffer(const uint16_t *z_buf);
extern void zeal_fb_set_win_pixel_z_buffer(const uint16_t *z_buf);
extern uint64_t zeal_fb_graph_rect(int64_t x, int64_t y,
                                   int64_t width, int64_t height,
                                   uint32_t color, int64_t left, int64_t top,
                                   int64_t right, int64_t bottom,
                                   uint16_t task_z);
extern uint64_t zeal_fb_graph_text(int64_t x, int64_t y, uint32_t color,
                                   int64_t left, int64_t top,
                                   int64_t right, int64_t bottom,
                                   const char *text, uint16_t task_z);
extern uint64_t zeal_fb_graph_line(int64_t x0, int64_t y0,
                                   int64_t x1, int64_t y1, uint32_t color,
                                   int64_t step, int64_t start,
                                   int64_t left, int64_t top,
                                   int64_t right, int64_t bottom,
                                   uint16_t task_z);
extern int64_t zc_tablet_sample(void);

/* Separate arenas from legacy hc_* so its per-demo reset cannot invalidate
 * modules loaded here. Both use splitting/coalescing and arbitrary-order Free. */
#define DATA_BYTES (128u * 1024u * 1024u)
#define CODE_BYTES (192u * 1024u * 1024u)
#define BLOCK_MAGIC 0x5a43424c4f434b31ull
struct block {
    uint64_t magic;
    size_t size, requested;
    struct block *prev, *next;
    CHeapCtrl *owner;
    uint64_t used, pad;
};
_Static_assert(sizeof(struct block) % 16 == 0, "allocator alignment");
static unsigned char data_arena[DATA_BYTES] __attribute__((aligned(16)));
static unsigned char code_arena[CODE_BYTES] __attribute__((section(".jit"), aligned(4096)));
static struct block *arenas[2];
static uint64_t arena_used_bytes[2];
struct aligned_guest_allocation {
    void *user, *base;
    size_t requested;
};
static struct aligned_guest_allocation aligned_guest_allocations[4096];
/* ZealOS memory reports read the system CBlkPool counters. The ARM64 bridge
 * allocates from fixed host arenas rather than upstream CMemBlk free lists,
 * so these mirrors expose the actual arena capacities and live allocations. */
static void *guest_sys_data_bp, *guest_sys_code_bp;
static size_t guest_pool_alloced_off = SIZE_MAX, guest_pool_used_off = SIZE_MAX;
/* Keep a separate address-ordered list of free blocks. First-fit allocation
 * stays byte-for-byte compatible with the original arena layout, while
 * avoiding a walk across every live compiler allocation on each request.
 * Free blocks reuse owner/pad for their free-list links. */
static struct block *arena_free_heads[2];
static CTask task;
CTask *Fs;
static CHeapCtrl data_heap, code_heap;
static zc_output_fn output_cb;
static int output_cb_faulted;
static char last_runtime_failure[256];
static char last_unresolved_symbol[256];
static zc_key_event_fn key_reader;
static zc_key_reset_fn key_reset;
static const unsigned char *source_archive;
static size_t archive_size;
struct source_archive_entry {
    char path[256];
    size_t size;
    const unsigned char *data;
};
static struct source_archive_entry *source_archive_index;
static size_t source_archive_index_count;
static int source_archive_index_state;
static zc_source_read_fn disk_reader;
static zc_source_write_fn disk_writer;
static zc_file_write_fn file_writer;
static zc_file_delete_fn file_deleter;
static jmp_buf guard;
static int guarded, ready, failed;
static jmp_buf compiler_recovery_guard;
static int compiler_recovery_active;
static uint64_t compiler_recovery_errors;
static int64_t compiler_recovery_exception;
static CLexer *guest_active_compile_lex;
static CCmpCtrl *guest_active_compile_cc;
#define GUEST_EXCEPT_COMPILER INT64_C(0x72656c69706d6f43)
#define GUEST_EXCEPT_BREAK INT64_C(0x6b61657242)
static int window_demo_loaded;
static int window_demo_restore_gui_terminal;
static int gui_terminal_active;
static void *guest_keydev_put_key;
static uint64_t guest_ctrl_alt_cbs[26];
/* Like SYS_CTRL_ALT_FLAGS, this is processed by the cooperative Yield path. */
static int guest_ctrl_alt_break_requested;
static char guest_ctrl_alt_no_shift_descs[26][96];
static char guest_ctrl_alt_shift_descs[26][96];
static void *guest_doc_recalc_stub;
static int gui_terminal_modules_loaded;
static int stock_startos_probe_trace;
static unsigned stock_startos_probe_trace_count;
static unsigned stock_startos_wait_trace_count;
static unsigned stock_startos_scheduler_trace_count;
static uint64_t stock_startos_wait_yield_trace_count;
static unsigned stock_startos_window_trace_count;
static uint64_t stock_startos_idle_predicate_count;
static unsigned stock_startos_post_resume_flags_count;
static int stock_startos_post_resume_trace;
static unsigned stock_startos_pump_sema_trace_count;
static unsigned stock_startos_sleep_trace_count;
static unsigned stock_startos_frame_trace_count;
static int stock_startos_first_frame_reported;
static unsigned stock_startos_complete_frame_count;
static void *stock_startos_probe_sys_task;
static void stock_startos_probe_prepare(void);
struct source_context;
/* Startup source loading begins before KernelB.HH creates the guest CTask.
 * Keep its stack context discoverable for the later task-binding handoff. */
static struct source_context *guest_active_source_context;
void zc_output(const char *s);

static int64_t host_stock_startos_mark(int64_t *a) {
    if (!stock_startos_probe_trace)
        return 0;
    if (a[0] == 381) {
        stock_startos_complete_frame_count++;
        if (!stock_startos_first_frame_reported) {
            zc_output("kernel: stock StartOS first live frame complete\n");
            stock_startos_first_frame_reported = 1;
        }
        if (stock_startos_complete_frame_count == 5)
            zc_output("kernel: stock StartOS five live frames complete\n");
    }
    return 0;
}

void zc_set_stock_startos_probe_trace(int enabled) {
    stock_startos_probe_trace = enabled != 0;
    stock_startos_probe_trace_count = 0;
    stock_startos_wait_trace_count = 0;
    stock_startos_scheduler_trace_count = 0;
    stock_startos_wait_yield_trace_count = 0;
    stock_startos_window_trace_count = 0;
    stock_startos_idle_predicate_count = 0;
    stock_startos_post_resume_flags_count = 0;
    stock_startos_pump_sema_trace_count = 0;
    stock_startos_sleep_trace_count = 0;
    stock_startos_frame_trace_count = 0;
    stock_startos_first_frame_reported = 0;
    stock_startos_complete_frame_count = 0;
    stock_startos_post_resume_trace = 0;
    if (stock_startos_probe_trace)
        stock_startos_probe_prepare();
}
static void guest_source_exec_trace(CLexer *lex, void *code) {
    if (!stock_startos_probe_trace || !lex)
        return;
    CLexFile *file = lex->file;
    int trace_make_system = 0;
    for (CLexFile *frame = file; frame; frame = frame->last) {
        if (frame->filename && strstr(frame->filename, "MakeSystem.ZC")) {
            trace_make_system = 1;
            break;
        }
    }
    if (stock_startos_probe_trace_count >= 1024 && !trace_make_system)
        return;
    char breadcrumb[320];
    snprintf(breadcrumb, sizeof(breadcrumb),
             "stock-startos: execute-directive %s:%lld token=%lld name=%s\n",
             file && file->filename ? file->filename : "<unknown>",
             (long long)(file ? file->ln + 1 : 0), (long long)lex->cur_tok,
             lex->string);
    zc_output(breadcrumb);
    stock_startos_probe_trace_count++;
    if (trace_make_system && code) {
        char callsite[512];
        size_t used = (size_t)snprintf(
            callsite, sizeof(callsite),
            "stock-startos: MakeSystem directive JIT code=%p words=",
            code);
        const uint32_t *words = (const uint32_t *)code;
        for (unsigned i = 0; i < 12 && used < sizeof(callsite); i++) {
            int n = snprintf(callsite + used, sizeof(callsite) - used,
                             "%s%08x", i ? "," : "", words[i]);
            if (n < 0 || (size_t)n >= sizeof(callsite) - used)
                break;
            used += (size_t)n;
        }
        if (used + 2 < sizeof(callsite)) {
            callsite[used++] = '\n';
            callsite[used] = '\0';
        }
        zc_output(callsite);
    }
}

const char *zc_debug_function_for_pc(uintptr_t pc, uintptr_t *offset) {
    CHashTable *table;
    CHashFun *best = NULL;
    uintptr_t best_pc = 0;
    uintptr_t code_lo = (uintptr_t)code_arena;
    uintptr_t code_hi = code_lo + sizeof(code_arena);
    if (offset)
        *offset = 0;
    if (!Fs || pc < code_lo || pc >= code_hi)
        return NULL;
    for (table = Fs->hash_table; table; table = table->next) {
        int64_t i;
        if (!table->body || table->mask < 0 || table->mask > 65535)
            continue;
        for (i = 0; i <= table->mask; ++i) {
            CHash *entry;
            for (entry = table->body[i]; entry; entry = entry->next) {
                if ((entry->type & HTT_FUN) &&
                    ((CHashFun *)entry)->fun_ptr) {
                    uintptr_t start = (uintptr_t)((CHashFun *)entry)->fun_ptr;
                    if (start >= code_lo && start <= pc && start > best_pc) {
                        best = (CHashFun *)entry;
                        best_pc = start;
                    }
                }
            }
        }
    }
    if (!best)
        return NULL;
    if (offset)
        *offset = pc - best_pc;
    return best->base.base.str;
}
const char *zc_debug_active_source(uint64_t *line) {
    CLexFile *file = guest_active_compile_lex ? guest_active_compile_lex->file : NULL;
    if (line) *line = file && file->ln >= 0 ? (uint64_t)file->ln + 1 : 0;
    return file ? file->filename : NULL;
}
static size_t loaded_modules;
static FILE files[16];
/* Kernel/KMain.ZC builds this table before KMathB is used. The current
 * freestanding bootstrap has no upstream startup sequence, so provide its
 * data binding here. Index 309 is 10^0; KMathB uses indices 1 through 617.
 * KMain allocates 617 elements but writes element 617; reserve all 618 here. */
static double pow10_values[618];
static double *pow10_I64_host = pow10_values;
/* Guest CTask storage remains separate from Aiwnios compiler CTask state.
 * Each child compiler table inherits its parent's names, matching pinned
 * Spawn, while these fibers still implement only cooperative scheduling. */
#define GUEST_APP_TASKS ZC_GUEST_APP_TASKS
#define GUEST_EXECUTIVE GUEST_APP_TASKS /* reserved CPU-0 job server */
#define GUEST_SYSTEM (GUEST_APP_TASKS + 1) /* original ServerTaskCont */
#define GUEST_TASKS ZC_GUEST_TASKS
#define GUEST_STACK_BYTES (64u * 1024u)
#define GUEST_STACK_MAX_BYTES (2u * 1024u * 1024u)
/* Stock ZealOS demos can queue 500 callbacks before their first Yield
 * (Demo/MultiCore/MPPrint.ZC). Keep the bridge pool above that burst size. */
#define GUEST_JOBS_MAX 1024u
#define GUEST_JOB_DEPTH_MAX 8u
#define GUEST_MESSAGE_MS_MOVE 4
#define GUEST_MESSAGE_MS_L_DOWN 5
#define GUEST_MESSAGE_MS_L_UP 6
#define GUEST_MESSAGE_MS_R_DOWN 9
#define GUEST_MESSAGE_MS_R_UP 10
#define GUEST_INPUT_FILTER_TASK (1u << 5) /* TASKf_INPUT_FILTER_TASK */
/* KernelA.HH CJob: keep the queue links and message fields at their original
 * offsets so guest code may inspect the pending queue through CTask. */
struct guest_job {
    struct guest_job *next, *last;
    void *ctrl;
    int64_t job_code, flags, message_code;
    void *addr, *fun_arg, *aux_str;
    int64_t aux1, aux2, res;
    void *spawned_task, *master_task;
};
struct guest_active_job {
    struct guest_active_job *previous;
    struct guest_job *job;
};
_Static_assert(sizeof(struct guest_job) == 112 &&
               offsetof(struct guest_job, message_code) == 40 &&
               offsetof(struct guest_job, aux_str) == 64 &&
               offsetof(struct guest_job, aux1) == 72 &&
               offsetof(struct guest_job, res) == 88 &&
               offsetof(struct guest_job, spawned_task) == 96 &&
               offsetof(struct guest_job, master_task) == 104,
               "pinned CJob layout");
enum guest_state { GUEST_UNUSED, GUEST_RUNNABLE, GUEST_DONE };
enum guest_entry {
    GUEST_ENTRY_NO_ARG, GUEST_ENTRY_SPAWN, GUEST_ENTRY_EXECUTIVE,
    GUEST_ENTRY_INPUT_FILTER, GUEST_ENTRY_SYSTEM
};
enum guest_wait {
    GUEST_WAIT_NONE, GUEST_WAIT_BIRTH, GUEST_WAIT_DEATH,
    GUEST_WAIT_IDLE, GUEST_WAIT_MESSAGE, GUEST_WAIT_SERVER, GUEST_WAIT_JOB,
    GUEST_WAIT_TIMER, GUEST_WAIT_IDLE_TIMEOUT, GUEST_WAIT_MESSAGE_TIMEOUT,
    GUEST_WAIT_KEY
};
struct guest_unwind;
struct guest_exception {
    struct guest_exception *next;
    struct guest_exception *caught_previous;
    unsigned depth;
    uint8_t previous_catch;
    int64_t previous_ch;
    struct guest_unwind *unwind;
    uint64_t irq_flags, irq_stack[8];
    unsigned irq_depth;
    jmp_buf context;
};
/* Native scopes participate in guest exception ordering. A guest catch keeps
 * scopes active at its SysTry; scopes entered afterward must unwind first.
 * A landing pad handles cleanup in its own C frame; cleanup-only scopes can
 * be retired directly while the throwing native frame is still on-stack. */
struct guest_unwind {
    struct guest_unwind *previous;
    struct guest_exception *top, *caught;
    void (*cleanup)(struct guest_unwind *);
    jmp_buf *landing;
    volatile int64_t exception;
    int64_t previous_ch;
    uint8_t previous_catch;
    uint64_t irq_flags, irq_stack[8];
    unsigned irq_depth;
};
struct source_context {
    struct source_context *previous;
    struct source_context *global_previous;
    unsigned char *mirror;
    unsigned char *previous_last_cc;
    unsigned char *option_target;
    int64_t flags;
    int interactive;
    int owned;
};
static void guest_context_attach_active_lex(CLexer *lex);
static int64_t host_stream_dir(int64_t *a);
static int load_inner(const char *path);
static void guest_bind_stream_dir(void);
struct user_compiler;
struct guest_fiber {
    uint64_t words[2048];
    uint64_t heap_words[256], code_heap_words[256];
    CHeapCtrl heap_owner;
    CTask compiler_task;
    CHeapCtrl compiler_heap, compiler_code_heap;
    void *prompt_cc;
    struct source_context *source_context;
    struct user_compiler *user_compilers;
    void *user_prompt_reader;
    void *user_output_writer;
    int user_output_suppressed, user_diagnostic_active;
    size_t user_diagnostic_length;
    char user_diagnostic[2048];
    uint64_t user_statements;
    jmp_buf context;
    unsigned char stack[GUEST_STACK_BYTES] __attribute__((aligned(16)));
    unsigned char *large_stack;
    size_t stack_size;
    void *entry, *data;
    int64_t result;
    enum guest_state state;
    unsigned started;
    enum guest_entry entry_kind;
    enum guest_wait wait_kind;
    void *wait_slot;
    void *wait_target;
    int64_t wait_number;
    uint64_t wait_deadline;
    int kill_requested;
    int ending;
    int break_pending;
    int key_wait_active;
    int source_job_active;
    uint64_t irq_flags_stack[8];
    unsigned irq_flags_depth;
    /* Live IF bit while this fiber is descheduled. Job.ZC may Yield under
     * PUSHFD/CLI; each fiber keeps its own mask across cooperative switches. */
    uint64_t irq_flags_live;
    int64_t last_polled_key_code;
    struct guest_active_job *active_jobs;
    struct guest_exception *except_top, *except_caught;
    struct guest_unwind *unwind;
    jmp_buf throw_context;
    jmp_buf end_context;
};
static struct guest_fiber guest_fibers[GUEST_TASKS];
/* Custom stacks use a separate owner so finish_guest can reclaim a task's
 * ordinary heap without freeing the stack it is currently running on. */
static CHeapCtrl guest_stack_heap;
static unsigned guest_current, guest_completed;
static uint64_t guest_task_serial;
/* The ARM64 runtime's linear data heap is the closest valid counterpart to
 * ZealOS's legacy contiguous heap bounds. */
static uint64_t guest_mem_heap_base, guest_mem_heap_limit;
/* KMain's stock pre-StartOS version formatting is supplied by the ARM64
 * bootstrap. Keep its string available to a direct StartOS compatibility
 * probe that begins after KernelC declarations but before KGlobals setup. */
static char guest_stock_startos_version_text[] = "ZealOS ARM64 V2.03.120";
static char *guest_stock_startos_version = guest_stock_startos_version_text;
static unsigned guest_job_count;
static struct guest_job *guest_tracked_jobs[GUEST_JOBS_MAX];
/* Parsing and code emission share one CPU and cannot switch tasks. Emitted
 * source code may switch after compilation finishes. */
static int guest_task_exe_active;
/* Only the CPU-0 executive runs call jobs. Unlike source compilation, a
 * precompiled callback may park on its own fiber stack and resume later. */
static int guest_job_call_active;
static int guest_background_dispatch;
static unsigned guest_idle_frame_divider;
static uint64_t guest_task_frame_count;
static uint64_t guest_direct_fb_frames, guest_direct_fb_missing;
static uint64_t guest_direct_fb_nonzero;
static uint32_t guest_direct_fb_first_pixel, guest_direct_fb_center_pixel;
static int guest_direct_fb_latched;
static CHashFun *guest_winmgr_tick_fun;
/* Keep source graphics updates inside the staged framebuffer transaction. */
static int guest_task_frame_active;
static int guest_task_frame_rgba_ready;
static uint8_t guest_mesh_previous_mask[800u * 600u];
static uintptr_t guest_mesh_previous_owner[800u * 600u];
static uint8_t guest_mesh_retired_mask[800u * 600u];
static uint64_t guest_mesh_retired_pixels, guest_mesh_retired_pending;
static uint64_t guest_mesh_overlay_calls;
static uint64_t guest_mesh_overlay_gate_skips;
static uint64_t guest_mesh_overlay_resource_skips;
static uint64_t guest_mesh_overlay_range_skips;
static uint64_t guest_mesh_overlay_applied_frames;
static uint64_t guest_mesh_overlay_pixels;
static uint64_t guest_mesh_overlay_zero_pixels;
static uint64_t guest_mesh_overlay_nonzero_pixels;
static uint64_t guest_mesh_overlay_rgba_frames;
static uint64_t guest_mesh_overlay_indexed_frames;
static size_t guest_mesh_overlay_sample_index = SIZE_MAX;
static uint32_t guest_mesh_overlay_sample_rgba;
static uint32_t guest_mesh_overlay_sample_scanout;
static void set_guest_task(void *p);
static int64_t guest_mp_count = 1;
static int64_t guest_sys_cache_line_width = 64;
/* KernelB normally exports this as the image's build date. The host-backed
 * ARM64 runtime supplies the equivalent CDate so version/help documents can
 * format the date without touching CMOS ports. CDate is { U32 time; I32 date; }.
 */
static struct guest_cdate {
    uint32_t time;
    int32_t date;
} guest_sys_compile_time;
static int parse_fixed_decimal(const char *text, unsigned digits, int *value) {
    int result = 0;
    for (unsigned i = 0; i < digits; i++) {
        if (text[i] < '0' || text[i] > '9')
            return 0;
        result = result * 10 + text[i] - '0';
    }
    *value = result;
    return 1;
}
static void init_guest_compile_time(void) {
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int month = 0, day = 0, year = 0;
    int hour = 0, minute = 0, second = 0;
    const char *date = __DATE__;
    const char *time = __TIME__;
    for (int i = 0; i < 12; i++)
        if (!strncmp(date, months[i], 3)) {
            month = i + 1;
            break;
        }
    date += 4;
    while (*date == ' ')
        date++;
    if (!month || !parse_fixed_decimal(date, 1, &day))
        return;
    if (date[1] >= '0' && date[1] <= '9')
        day = day * 10 + date[1] - '0';
    date += date[1] >= '0' && date[1] <= '9' ? 2 : 1;
    while (*date == ' ')
        date++;
    if (!parse_fixed_decimal(date, 4, &year) ||
        !parse_fixed_decimal(time, 2, &hour) || time[2] != ':' ||
        !parse_fixed_decimal(time + 3, 2, &minute) || time[5] != ':' ||
        !parse_fixed_decimal(time + 6, 2, &second))
        return;
    if (!month || day < 1 || day > 31 || year < 1 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 60)
        return;
    int64_t prior_year = (int64_t)year - 1;
    int64_t days = (int64_t)year * 365 + prior_year / 4 - prior_year / 100 +
                   prior_year / 400 - prior_year / 4000;
    static const int month_days[] =
        {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = (year % 4 == 0 && year % 100 != 0) ||
               (year % 400 == 0 && year % 4000 != 0);
    for (int i = 1; i < month; i++)
        days += month_days[i] + (i == 2 && leap);
    days += day - 1;
    uint64_t seconds = (uint64_t)hour * 3600 + minute * 60 + second;
    guest_sys_compile_time.date = (int32_t)days;
    guest_sys_compile_time.time = (uint32_t)((seconds << 32) / 86400);
}
static void *guest_cpu_structs;
static size_t guest_cpu_struct_size;
static void *guest_kbd_state;
static void *guest_autocomplete_state;
static void *guest_task_being_screen_updated;
static void *guest_screencast_state;
struct guest_screencast_layout {
    size_t state_size, sound_head_off;
    size_t t0_now_off, t0_tS_off, print_format_off;
    size_t dc_off, dc2_alias_off, record_off, just_audio_off, ona_off;
    size_t sound_size, sound_next_off, sound_last_off, sound_tS_off, sound_ona_off;
    int ready;
} guest_screencast_layout;
static struct guest_counts {
    int64_t jiffies, timer, time_stamp_freq, time_stamp_kHz_freq;
    int64_t time_stamp_freq_initial;
    uint8_t time_stamp_calibrated;
} guest_counts;
static uint64_t guest_tS_bits;
_Static_assert(offsetof(struct guest_counts, time_stamp_freq) == 16 &&
               sizeof(struct guest_counts) == 48, "pinned counts layout");
/* KernelB's pinned CProgress layout and KStart32's scalar aliases. */
struct guest_progress {
    int64_t val, max;
    double t0, tf;
    uint8_t desc[48];
};
static struct guest_progress guest_progresses[4];
_Static_assert(offsetof(struct guest_progress, desc) == 32 &&
               sizeof(struct guest_progress) == 80,
               "pinned CProgress layout");
/* KernelB: CSema sys_semas[SEMA_SEMAS_NUM]; each CSema is one cache line. */
#define GUEST_SEMA_NUM 21
#define GUEST_SEMA_STRIDE 128
static uint8_t guest_sys_semas[GUEST_SEMA_NUM * GUEST_SEMA_STRIDE];
/* Pinned KernelB.HH exposes this as SYS_FOCUS_TASK. NULL preserves the
 * bootstrap convention that the task actively scanning owns device input. */
static void *guest_focus_task;
/* Live keyboard routing diagnostics: distinguish device events from events
 * posted to the focused guest task and consumed by the graphical terminal. */
static uint64_t guest_keyboard_route_polls;
static uint64_t guest_keyboard_route_reads;
static uint64_t guest_keyboard_route_posts;
static uint64_t guest_keyboard_route_drops;
static uint64_t guest_keyboard_focus_changes_during_poll;
static int64_t guest_keyboard_focus_change_first_old;
static int64_t guest_keyboard_focus_change_first_new;
static int64_t guest_keyboard_focus_change_last_old;
static int64_t guest_keyboard_focus_change_last_new;
static void *guest_keyboard_focus_last_polled;
static uint64_t guest_host_message_scan_calls;
static uint64_t guest_host_key_scan_calls;
static uint64_t guest_host_key_get_calls;
static uint64_t guest_host_put_key_calls;
static int64_t guest_host_put_key_last_char;
static int64_t guest_host_put_key_last_task;
static int guest_host_put_key_last_doc_active;
static int64_t guest_keyboard_route_last_type;
static int64_t guest_keyboard_route_last_arg1;
static int64_t guest_keyboard_route_last_arg2;
static uint64_t guest_message_scan_key_hits[GUEST_TASKS][2];
static uint64_t guest_xcal_key_dequeues;
static uint64_t guest_xcal_key_deletes;
static int64_t guest_xcal_last_dequeue_code;
static int64_t guest_xcal_last_dequeue_ch;
static int64_t guest_xcal_last_dequeue_scan;
static int64_t guest_xcal_last_dequeue_task;
static uint64_t guest_xcal_message_scans;
static int64_t poll_guest_keys(void);
static int64_t guest_xcal_last_scan_task;
static uint64_t guest_xcal_scans_with_pending;
static int64_t guest_xcal_last_pending_code;
static uint64_t guest_xcal_focus_posts;
static int64_t guest_xcal_last_focus_post_type;
static int64_t guest_xcal_last_focus_post_scan;
static unsigned guest_xcal_frame_trace_budget;
static unsigned guest_xcal_input_trace_budget;
static uint64_t guest_xcal_frame_trace_count;
static unsigned guest_xcal_ode_trace_budget;
static int64_t host_monotonic_ns(int64_t *a);
static unsigned guest_xcal_yield_trace_budget;
static int64_t guest_keyboard_last_final_target;
static int64_t guest_keyboard_last_final_target_flags;
static int64_t guest_message_scan_last_consumer;
static int64_t guest_message_scan_last_code;
static int64_t guest_message_scan_last_arg1;
static int64_t guest_message_scan_last_arg2;
static int64_t guest_message_scan_last_task;
static int64_t guest_keyboard_route_last_target;
static int64_t guest_keyboard_route_final_target;
static int64_t guest_keyboard_route_event_target;
static int64_t guest_keyboard_route_next_filter;
static int64_t guest_keyboard_route_initial_flags;
static int64_t guest_keyboard_route_next_flags;
static int64_t guest_keyboard_post_initial_target;
static int64_t guest_keyboard_post_initial_flags;
static int64_t guest_keyboard_post_final_target;
static int64_t guest_keyboard_post_final_flags;
static int64_t guest_keyboard_post_filter_hops;
#define GUEST_KEY_ROUTE_TRACE_MAX 32
static uint64_t guest_key_route_trace_count;
static int64_t guest_key_route_trace_type[GUEST_KEY_ROUTE_TRACE_MAX];
static int64_t guest_key_route_trace_target[GUEST_KEY_ROUTE_TRACE_MAX];
static int64_t guest_key_route_trace_recipient[GUEST_KEY_ROUTE_TRACE_MAX];
static int64_t guest_key_route_trace_scan[GUEST_KEY_ROUTE_TRACE_MAX];
static uint64_t guest_focus_next_calls;
static int64_t guest_focus_next_old;
static int64_t guest_focus_next_new;
static uint64_t guest_focus_invalid_resets;
static int64_t guest_focus_invalid_task;
static uint64_t guest_focus_cancel_restores;
static int64_t guest_focus_cancel_master;
static int64_t guest_parent_off, guest_number_off, guest_name_off, guest_flags_off;
static int64_t guest_title_off, guest_title_src_off;
static int64_t guest_wake_jiffy_off;
static int64_t guest_gs_off;
static int64_t guest_display_flags_off;
static int64_t guest_put_doc_off, guest_display_doc_off, guest_border_doc_off;
static int64_t guest_win_inhibit_off;
static int64_t guest_win_left_off, guest_win_right_off;
static int64_t guest_win_top_off, guest_win_bottom_off, guest_text_attr_off;
static int64_t guest_next_task_off, guest_last_task_off;
static int64_t guest_next_sibling_off, guest_last_sibling_off;
static int64_t guest_next_child_off, guest_last_child_off;
static int64_t guest_next_ctrl_off, guest_last_ctrl_off;
static int64_t guest_next_ode_off, guest_last_ode_off;
static int64_t guest_popup_off;
static int64_t guest_win_inhibit_off;
static int64_t guest_data_heap_off, guest_code_heap_off;
static int64_t guest_answer_off, guest_answer_type_off, guest_answer_time_off;
static int64_t guest_new_answer_off;
static int64_t guest_end_cb_off;
static int64_t guest_input_filter_off, guest_next_filter_off, guest_server_ctrl_off;
static int64_t guest_heap_sig_off, guest_heap_used_off, guest_heap_alloced_off, guest_heap_task_off;
static int64_t guest_except_ch_off, guest_catch_except_off;
static int64_t guest_hash_table_off;
static int64_t guest_cur_dir_off;
static char **guest_home_dir_ptr;
static int64_t guest_next_cc_off, guest_last_cc_off;
static int64_t guest_last_fun_off, guest_fun_size, guest_fun_name_off;
static int64_t guest_fun_type_off, guest_fun_flags_off;
static int64_t guest_fun_argc_off, guest_fun_code_off;
static int64_t guest_cc_size, guest_cc_flags_off, guest_cc_opts_off;
static int64_t guest_cc_files_off, guest_cc_errors_off, guest_cc_token_off;
static int64_t guest_lex_size, guest_lex_buf_off, guest_lex_ptr_off;
static int64_t guest_lex_line_off, guest_lex_flags_off, guest_lex_name_off;
static int64_t guest_lex_depth_off, guest_lex_start_off;
static int64_t guest_lex_doc_off, guest_lex_entry_off;
static void *guest_prompt_context(void);
static int guest_task_bound;
static int source_winmgr_active;
extern uint64_t zeal_fb_text_cols(void), zeal_fb_text_rows(void);
extern uint64_t zeal_fb_screen_width(void), zeal_fb_screen_height(void);
extern uint64_t zeal_fb_pitch_bytes(void), zeal_fb_bits_per_pixel(void);
extern uint64_t zeal_fb_address(void);
extern uint64_t zeal_fb_nonblack_pixels(void);
extern uint64_t zeal_fb_task_frame_begin(uint8_t *surface, uint32_t *rgba,
                                         uint64_t stride, uint64_t rows);
extern uint64_t zeal_fb_task_frame_end(uint64_t use_rgba);
extern void zeal_fb_task_frame_cancel(void);
extern void zeal_fb_task_frame_overlay_begin(void);
extern void zeal_fb_task_frame_overlay_end(void);
extern void zeal_fb_task_text_reset(unsigned slot);
extern uint64_t zeal_fb_task_text_write(unsigned slot, int64_t left,
                                         int64_t right, int64_t top,
                                         int64_t bottom, uint32_t attr,
                                         const char *text);
extern uint64_t zeal_fb_task_text_compose(unsigned slot, int64_t left,
                                           int64_t right, int64_t top,
                                           int64_t bottom, uint32_t *text_base,
                                           int64_t stride,
                                           const uint16_t *z_buf,
                                           uint16_t task_z);
extern uint64_t zeal_fb_shell_text_compose(uint32_t *text_base,
                                            int64_t stride);
static void guest_task_text_output(const char *text);
static uint32_t *guest_flags(struct guest_fiber *f);
static void guest_raise(int64_t code) __attribute__((noreturn));
static void guest_unwind_all(void);
static int64_t host_rflags_get(int64_t *a);
static int64_t host_rflags_set(int64_t *a);
static int64_t host_pass_trace(int64_t *a);
static int64_t execute_source_result(const char *path, const char *src,
                                     int return_expr, int record_answer);
extern void __clear_cache(void *, void *);
extern int64_t zc_gui_shell_exec(int64_t *);
extern int64_t zc_source_editor_overlay_render(int64_t *);
void zc_fail(const char *s) __attribute__((noreturn));

void zc_output(const char *s) {
    uintptr_t callback = (uintptr_t)output_cb;
    if (output_cb && callback < UINT64_C(0xffff000000000000)) {
        fprintf(stderr,
                "guest_runtime_callback_corrupt output=%p task=%u Fs=%p\n",
                (void *)callback, guest_current, (void *)Fs);
        output_cb = NULL;
        output_cb_faulted = 1;
    }
    if (output_cb)
        output_cb(s);
    else if (output_cb_faulted && s)
        fprintf(stderr, "%s", s);
    if (guest_task_bound && s) {
        struct guest_fiber *f = &guest_fibers[guest_current];
        if (f->user_diagnostic_active) {
            size_t n = strlen(s), avail = sizeof(f->user_diagnostic) - 1 - f->user_diagnostic_length;
            if (n > avail) n = avail;
            memcpy(f->user_diagnostic + f->user_diagnostic_length, s, n);
            f->user_diagnostic_length += n;
            f->user_diagnostic[f->user_diagnostic_length] = 0;
        }
    }
}
void zc_set_source_reader(zc_source_read_fn read) { disk_reader = read; }
void zc_set_source_writer(zc_source_write_fn write) { disk_writer = write; }
void zc_set_file_writer(zc_file_write_fn write) { file_writer = write; }
void zc_set_file_deleter(zc_file_delete_fn delete_file) { file_deleter = delete_file; }
void zc_set_key_reader(zc_key_event_fn read, zc_key_reset_fn reset) {
    key_reader = read;
    key_reset = reset;
}
void zc_fail(const char *s) {
    snprintf(last_runtime_failure, sizeof(last_runtime_failure), "%s",
             s ? s : "(no reason)");
    compiler_recovery_active = 0;
    if (guest_task_bound && guest_fibers[guest_current].irq_flags_depth) {
        struct guest_fiber *f = &guest_fibers[guest_current];
        if (f->irq_flags_stack[0] & (1u << 9))
            __asm__ volatile("msr daifclr, #2\n\tisb" ::: "memory");
        else
            __asm__ volatile("msr daifset, #2\n\tisb" ::: "memory");
        f->irq_flags_depth = 0;
    }
    zc_output("zc: ");
    zc_output(s);
    zc_output("\n");
    if (s && strstr(s, "data arena exhausted")) {
        char detail[192];
        size_t index = 0;
        for (struct block *b = arenas[0]; b; b = b->next) {
            if (b->used && b->requested >= 1024 * 1024) {
                uintptr_t caller_offset = 0;
                const char *caller = zc_debug_function_for_pc(
                    (uintptr_t)b->pad, &caller_offset);
                snprintf(detail, sizeof(detail),
                         "large_live[%zu]: offset=%zu requested=%zu block=%zu owner_used=%lld caller=%s+0x%lx pc=0x%lx\n",
                         index++, (size_t)((unsigned char *)b - data_arena),
                         b->requested, b->size,
                         (long long)(b->owner ? b->owner->used_u8s : -1),
                         caller ? caller : "unknown",
                         (unsigned long)caller_offset,
                         (unsigned long)b->pad);
                zc_output(detail);
            }
        }
        if (!index)
            zc_output("large_live: none\n");
    }
    failed = 1;
    if (guarded) {
        /* A failed guest call may be running on a fiber stack. The guard is
         * on the shell's stack, so restore its task pointer before unwinding. */
        if (guest_task_bound) {
            guest_current = 0;
            Fs = &task;
            __asm__ volatile("msr tpidr_el1, %0\n\tisb" : : "r"(guest_fibers[0].words) : "memory");
        }
        longjmp(guard, 1);
    }
    for (;;)
        __asm__ volatile("wfi");
}
void AIWNIOS_throw(uint64_t code) {
    (void)code;
    if (compiler_recovery_active) {
        compiler_recovery_exception = GUEST_EXCEPT_COMPILER;
        compiler_recovery_active = 0;
        longjmp(compiler_recovery_guard, 1);
    }
    zc_fail("compile failed; use zreset to discard the session");
}
void DoNothing(void) {
    uintptr_t return_pc = (uintptr_t)__builtin_return_address(0);
    uintptr_t offset = 0;
    const char *function = zc_debug_function_for_pc(return_pc, &offset);
    if (return_pc >= (uintptr_t)code_arena + 16 &&
        return_pc < (uintptr_t)code_arena + sizeof(code_arena)) {
        const uint32_t *insn = (const uint32_t *)(return_pc - 16);
        printf("zc: unresolved callsite pc=%p insn=%08x,%08x,%08x,%08x\n",
               (void *)return_pc, insn[0], insn[1], insn[2], insn[3]);
        /* Imported calls load CHashFun.fun_ptr through MOVZ/MOVK/LDR.
         * Resolve the loaded slot back to its hash entry so the guest error
         * tells us which symbol still points at DoNothing. */
        {
            const uint32_t *call = (const uint32_t *)(return_pc - 64);
            unsigned ldr_index;
            for (ldr_index = 0; ldr_index < 15; ++ldr_index) {
                uint32_t ldr = call[ldr_index];
                unsigned base_reg, dest_reg, j, start;
                uint64_t slot_value = 0;
                int have_movz = 0;
                if ((ldr & 0xffc00000) != 0xf9400000)
                    continue;
                base_reg = (ldr >> 5) & 31;
                dest_reg = ldr & 31;
                if (base_reg != dest_reg)
                    continue;
                start = ldr_index > 4 ? ldr_index - 4 : 0;
                for (j = start; j < ldr_index; ++j) {
                    uint32_t wide = call[j];
                    unsigned rd = wide & 31;
                    unsigned shift = ((wide >> 21) & 3) * 16;
                    uint64_t mask = UINT64_C(0xffff) << shift;
                    uint64_t imm16 = (wide >> 5) & 0xffff;
                    if (rd != dest_reg)
                        continue;
                    if ((wide & 0xff800000) == 0xd2800000) {
                        slot_value = imm16 << shift;
                        have_movz = 1;
                    } else if ((wide & 0xff800000) == 0xf2800000 &&
                               have_movz) {
                        slot_value = (slot_value & ~mask) | (imm16 << shift);
                    }
                }
                if (!have_movz)
                    continue;
            {
            uintptr_t slot = (uintptr_t)slot_value +
                             (uintptr_t)(((ldr >> 10) & 0xfff) * 8);
            CHashTable *table;
            for (table = Fs ? Fs->hash_table : NULL; table;
                 table = table->next) {
                int64_t i;
                if (!table->body || table->mask < 0 || table->mask > 65535)
                    continue;
                for (i = 0; i <= table->mask; ++i) {
                    CHash *entry;
                    for (entry = table->body[i]; entry; entry = entry->next) {
                        if ((entry->type & HTT_FUN) &&
                            (uintptr_t)&((CHashFun *)entry)->fun_ptr == slot) {
                            snprintf(last_unresolved_symbol,
                                     sizeof(last_unresolved_symbol), "%s",
                                     entry->str ? entry->str : "(unnamed)");
                            printf("zc: unresolved symbol=%s target=%p\n",
                                   entry->str, ((CHashFun *)entry)->fun_ptr);
                            goto unresolved_symbol_reported;
                        }
                    }
                }
            }
            snprintf(last_unresolved_symbol, sizeof(last_unresolved_symbol),
                     "slot=%p target=%p not in hash table", (void *)slot,
                     *(void **)slot);
            printf("zc: unresolved symbol slot=%p target=%p not in hash table\n",
                   (void *)slot, *(void **)slot);
            }
            break;
        }
unresolved_symbol_reported:
        ;
    }
    }
    if (function)
        printf("zc: unresolved external call from %s+0x%lx\n", function,
               (unsigned long)offset);
    else
        printf("zc: unresolved external call from pc=0x%lx\n",
               (unsigned long)return_pc);
    zc_fail("unresolved external call");
}

static void arena_init(unsigned i, void *p, size_t size) {
    arenas[i] = p;
    *arenas[i] = (struct block){.magic = BLOCK_MAGIC, .size = size - sizeof(struct block)};
    arena_free_heads[i] = arenas[i];
    arena_used_bytes[i] = 0;
}
static void sync_guest_system_pools(void) {
    void *pools[2] = {guest_sys_data_bp, guest_sys_code_bp};
    const uint64_t capacity[2] = {DATA_BYTES - sizeof(struct block),
                                  CODE_BYTES - sizeof(struct block)};
    if (guest_pool_alloced_off == SIZE_MAX || guest_pool_used_off == SIZE_MAX)
        return;
    for (unsigned i = 0; i < 2; i++) {
        if (!pools[i])
            continue;
        memcpy((unsigned char *)pools[i] + guest_pool_alloced_off,
               &capacity[i], sizeof(capacity[i]));
        memcpy((unsigned char *)pools[i] + guest_pool_used_off,
               &arena_used_bytes[i], sizeof(arena_used_bytes[i]));
    }
}
static struct block *free_prev(const struct block *b) {
    return (struct block *)(uintptr_t)b->owner;
}
static struct block *free_next(const struct block *b) {
    return (struct block *)(uintptr_t)b->pad;
}
static void free_list_remove(unsigned a, struct block *b) {
    struct block *prev = free_prev(b), *next = free_next(b);
    if (prev)
        prev->pad = (uint64_t)(uintptr_t)next;
    else
        arena_free_heads[a] = next;
    if (next)
        next->owner = (CHeapCtrl *)prev;
    b->owner = NULL;
    b->pad = 0;
}
static void free_list_replace(unsigned a, struct block *old, struct block *replacement) {
    struct block *prev = free_prev(old), *next = free_next(old);
    replacement->owner = (CHeapCtrl *)prev;
    replacement->pad = (uint64_t)(uintptr_t)next;
    if (prev)
        prev->pad = (uint64_t)(uintptr_t)replacement;
    else
        arena_free_heads[a] = replacement;
    if (next)
        next->owner = (CHeapCtrl *)replacement;
}
static void free_list_insert(unsigned a, struct block *b) {
    struct block *prev = NULL, *next = arena_free_heads[a];
    uintptr_t address = (uintptr_t)b;
    while (next && (uintptr_t)next < address) {
        prev = next;
        next = free_next(next);
    }
    b->owner = (CHeapCtrl *)prev;
    b->pad = (uint64_t)(uintptr_t)next;
    if (prev)
        prev->pad = (uint64_t)(uintptr_t)b;
    else
        arena_free_heads[a] = b;
    if (next)
        next->owner = (CHeapCtrl *)b;
}
static CHeapCtrl *heap_for(void *t) {
    /* Aiwnios parser allocations use the currently compiling task; queued
     * jobs below pass &data_heap explicitly because they can outlive it. */
    if (!t || t == Fs)
        return Fs && Fs->heap ? Fs->heap : &data_heap;
    return t;
}
static void sync_guest_heap(CHeapCtrl *owner) {
    if (!guest_task_bound)
        return;
    for (unsigned i = 0; i < GUEST_TASKS; i++) {
        struct guest_fiber *f = &guest_fibers[i];
        if (owner == &f->heap_owner && f->state != GUEST_UNUSED) {
            *(int64_t *)((unsigned char *)f->heap_words + guest_heap_used_off) = owner->used_u8s;
            /* Our shared arenas do not reserve unused blocks to individual
             * tasks. Their assigned bytes therefore equal their live bytes. */
            *(int64_t *)((unsigned char *)f->heap_words + guest_heap_alloced_off) = owner->used_u8s;
            return;
        }
        if (f->state != GUEST_UNUSED &&
            owner == (i ? &f->compiler_code_heap : &code_heap)) {
            *(int64_t *)((unsigned char *)f->code_heap_words + guest_heap_used_off) = owner->used_u8s;
            *(int64_t *)((unsigned char *)f->code_heap_words + guest_heap_alloced_off) = owner->used_u8s;
            return;
        }
    }
}
static void *arena_alloc(int64_t count, void *t, uintptr_t caller_pc) {
    if (count < 0 || (uint64_t)count > DATA_BYTES) {
        static char msg[96];
        snprintf(msg, sizeof(msg),
                 "allocation size out of range (%lld)%s",
                 (long long)count,
                 ((uint64_t)count >> 48) == 0xfff8ull ? " nan-bits" : "");
        zc_fail(msg);
    }
    CHeapCtrl *owner = heap_for(t);
    unsigned a = owner->is_code_heap ? 1 : 0;
    size_t n = ((size_t)count + 15) & ~(size_t)15;
    if (!n)
        n = 16;
    for (struct block *b = arena_free_heads[a]; b; b = free_next(b)) {
        if (b->size < n)
            continue;
        if (b->size >= n + sizeof(*b) + 16) {
            struct block *tail = (void *)((unsigned char *)(b + 1) + n);
            *tail = (struct block){
                .magic = BLOCK_MAGIC, .size = b->size - n - sizeof(*b), .prev = b, .next = b->next};
            if (tail->next)
                tail->next->prev = tail;
            b->next = tail;
            b->size = n;
            free_list_replace(a, b, tail);
        } else {
            free_list_remove(a, b);
        }
        b->used = 1;
        b->requested = (size_t)count;
        b->owner = owner;
        /* Free blocks use pad for their free-list link. While allocated,
         * retain the guest call site to make large arena diagnostics useful. */
        b->pad = caller_pc;
        owner->used_u8s += (int64_t)b->size;
        arena_used_bytes[a] += b->size;
        sync_guest_heap(owner);
        sync_guest_system_pools();
        return b + 1;
    }
    {
        size_t free_total = 0, largest = 0, free_count = 0;
        char msg[256];
        for (struct block *b = arena_free_heads[a]; b && free_count < 65536;
             b = free_next(b)) {
            free_total += b->size;
            if (b->size > largest)
                largest = b->size;
            free_count++;
        }
        snprintf(msg, sizeof(msg),
                 "%s (request=%lld aligned=%zu owner_used=%lld free=%zu largest=%zu blocks=%zu)",
                 a ? "code arena exhausted" : "data arena exhausted",
                 (long long)count, n, (long long)owner->used_u8s,
                 free_total, largest, free_count);
        zc_fail(msg);
    }
}
void *__AIWNIOS_MAlloc(int64_t count, void *t) {
    return arena_alloc(count, t, (uintptr_t)__builtin_return_address(0));
}
static struct block *get_block(void *p) {
    uintptr_t v = (uintptr_t)p;
    int valid = (v >= (uintptr_t)data_arena + sizeof(struct block) &&
                 v < (uintptr_t)data_arena + DATA_BYTES) ||
                (v >= (uintptr_t)code_arena + sizeof(struct block) &&
                 v < (uintptr_t)code_arena + CODE_BYTES);
    if (!valid || v % 16)
        zc_fail("invalid heap pointer");
    struct block *b = (struct block *)p - 1;
    if (b->magic != BLOCK_MAGIC || !b->used) {
        printf("zc: invalid free pointer=%p header=%p magic=%lx used=%d\n",
               p, (void *)b, (unsigned long)b->magic, b->used);
        zc_fail("invalid or duplicate free");
    }
    return b;
}
static struct block *release(struct block *b) {
    CHeapCtrl *owner = b->owner;
    unsigned a = (uintptr_t)b >= (uintptr_t)code_arena &&
                 (uintptr_t)b < (uintptr_t)code_arena + CODE_BYTES;
    owner->used_u8s -= (int64_t)b->size;
    arena_used_bytes[a] -= b->size;
    sync_guest_heap(owner);
    sync_guest_system_pools();
    b->used = 0;
    b->owner = NULL;
    b->requested = 0;
    b->pad = 0;
    free_list_insert(a, b);
    if (b->next && !b->next->used) {
        struct block *n = b->next;
        free_list_remove(a, n);
        b->size += sizeof(*n) + n->size;
        b->next = n->next;
        n->magic = 0;
        if (b->next)
            b->next->prev = b;
    }
    if (b->prev && !b->prev->used) {
        struct block *p = b->prev;
        free_list_remove(a, b);
        p->size += sizeof(*b) + b->size;
        p->next = b->next;
        b->magic = 0;
        if (p->next)
            p->next->prev = p;
        b = p;
    }
    return b;
}
void __AIWNIOS_Free(void *p) {
    if (p)
        release(get_block(p));
}
void *__AIWNIOS_CAlloc(int64_t n, void *t) {
    void *p = __AIWNIOS_MAlloc(n, t);
    memset(p, 0, (size_t)n);
    return p;
}
char *__AIWNIOS_StrDup(char *s, void *t) {
    size_t n = strlen(s) + 1;
    char *p = __AIWNIOS_MAlloc((int64_t)n, t);
    memcpy(p, s, n);
    return p;
}
int64_t MSize(void *p) { return p ? (int64_t)get_block(p)->requested : 0; }
CHeapCtrl *HeapCtrlInit(CHeapCtrl *h, CTask *t, int64_t code) {
    if (!h)
        h = __AIWNIOS_CAlloc(sizeof(*h), NULL);
    h->is_code_heap = (int32_t)code;
    h->mem_task = t;
    return h;
}
void HeapCtrlDel(CHeapCtrl *h) {
    for (unsigned a = 0; a < 2; a++)
        for (struct block *b = arenas[a]; b;)
            b = (b->used && b->owner == h) ? release(b)->next : b->next;
    __AIWNIOS_Free(h);
}
void *malloc(size_t n) { return __AIWNIOS_MAlloc((int64_t)n, NULL); }
void *calloc(size_t n, size_t s) {
    if (s && n > SIZE_MAX / s)
        zc_fail("allocation overflow");
    return __AIWNIOS_CAlloc((int64_t)(n * s), NULL);
}
void free(void *p) { __AIWNIOS_Free(p); }
void *realloc(void *p, size_t n) {
    if (!n) {
        free(p);
        return NULL;
    }
    void *q = malloc(n);
    if (p) {
        size_t old = (size_t)MSize(p);
        memcpy(q, p, n < old ? n : old);
        free(p);
    }
    return q;
}

/* Deterministic ustar archive, supplied as a Limine module. No guest file
 * content is generated by this reader; source bytes are copied unchanged. */
static int normal_path(const char *src, char out[128]) {
    size_t n = 0;
    while (*src) {
        while (*src == '/')
            src++;
        const char *start = src;
        while (*src && *src != '/')
            src++;
        size_t len = (size_t)(src - start);
        if (!len)
            break;
        if (len == 1 && start[0] == '.')
            continue;
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            while (n && out[n - 1] != '/')
                n--;
            if (n)
                n--;
            continue;
        }
        if (n + len + 2 > 128)
            return -1;
        if (n)
            out[n++] = '/';
        memcpy(out + n, start, len);
        n += len;
    }
    out[n] = 0;
    return 0;
}
/* The bootstrap source volume has one namespace, without ZealOS drive
 * letters. Keep compiler archive lookup root-relative; resolve application
 * paths against the calling task only at the public file API boundary. */
static const char *guest_current_dir(void) {
    const char *dir = guest_task_bound
        ? *(char **)((unsigned char *)guest_fibers[guest_current].words + guest_cur_dir_off)
        : NULL;
    return dir ? dir : "/";
}
static const char *guest_home_suffix(const char *path) {
    const char *suffix = NULL;
    for (const char *part = path; *part;) {
        while (*part == '/') part++;
        if (*part == '~' && (!part[1] || part[1] == '/')) suffix = part + 1;
        while (*part && *part != '/') part++;
    }
    return suffix;
}
static int guest_path(const char *path, char out[134]) {
    char joined[256], expanded[256], name[128];
    if (!path || !*path)
        return -1;
    int disk = !strncmp(path, "disk:", 5);
    int ram = !strncmp(path, "ram:", 4);
    const char *src = path + (disk ? 5 : ram ? 4 : 0);
    if (!disk && !ram && src[1] == ':') {
        unsigned char drive = (unsigned char)src[0];
        if (drive >= 'a' && drive <= 'z') drive -= 'a' - 'A';
        if (drive == 'D') {
            disk = 1;
            src += 2;
        } else if (drive == 'B') {
            ram = 1;
            src += 2;
        } else if (drive == 'C') {
            src += 2;
        }
        if (!*src) src = "/";
    }
    /* Boot/home drive roots both name the sole source volume. This does not
     * introduce other drive letters or mounted-volume services. */
    if (!disk && ((!strncmp(src, "::", 2) || !strncmp(src, "~:", 2)) &&
                  (!src[2] || src[2] == '/'))) {
        src += 2;
        if (!*src) src = "/";
    }
    size_t length = strlen(src);
    if (length >= 128 || strchr(src, ':') || strchr(src, '\\'))
        return -1;
    if (!disk && !ram && src[0] != '/') {
        const char *dir = guest_current_dir();
        if (!strncmp(dir, "disk:", 5)) {
            disk = 1;
            dir += 5;
        } else if (!strncmp(dir, "ram:", 4)) {
            ram = 1;
            dir += 4;
        }
        size_t dir_len = strlen(dir);
        if (dir_len + length + 2 > sizeof(joined))
            return -1;
        memcpy(joined, dir, dir_len);
        joined[dir_len] = '/';
        memcpy(joined + dir_len + 1, src, length + 1);
        src = joined;
    }
    /* DiskStrA's standalone '~' component resets the path to home, even
     * after earlier components. HomeSet stores a canonical absolute path in
     * the real guest blkdev globals; do not cache the string it can replace. */
    const char *suffix = guest_home_suffix(src);
    if (suffix) {
        const char *home = guest_home_dir_ptr ? *guest_home_dir_ptr : NULL;
        if (!home || *home != '/' || strchr(home, ':') ||
            strlen(home) + strlen(suffix) + 1 > sizeof(expanded))
            return -1;
        size_t home_len = strlen(home);
        memcpy(expanded, home, home_len);
        memcpy(expanded + home_len, suffix, strlen(suffix) + 1);
        src = expanded;
    }
    if (normal_path(src, name))
        return -1;
    size_t prefix = disk ? 5 : ram ? 4 : 0;
    if (disk)
        memcpy(out, "disk:", prefix);
    else if (ram)
        memcpy(out, "ram:", prefix);
    out[prefix] = '/';
    memcpy(out + prefix + 1, name, strlen(name) + 1);
    return 0;
}
static int64_t host_source_path(int64_t *a) {
    char path[134];
    if (guest_path((const char *)(uintptr_t)a[0], path))
        return 0;
    CHeapCtrl *owner = guest_task_bound ? &guest_fibers[guest_current].heap_owner : &data_heap;
    return (int64_t)(uintptr_t)__AIWNIOS_StrDup(path, owner);
}
static int octal(const unsigned char *p, size_t n, size_t *out) {
    size_t r = 0;
    int seen = 0;
    for (size_t i = 0; i < n; i++) {
        if (!p[i] || p[i] == ' ') {
            if (seen)
                break;
            else
                continue;
        }
        if (p[i] < '0' || p[i] > '7' || r > SIZE_MAX / 8)
            return -1;
        r = r * 8 + (p[i] - '0');
        seen = 1;
    }
    *out = r;
    return 0;
}
static int source_archive_entry_compare(const void *left, const void *right) {
    const struct source_archive_entry *a = left;
    const struct source_archive_entry *b = right;
    return strcmp(a->path, b->path);
}
static int source_archive_index_build(void) {
    if (source_archive_index_state)
        return source_archive_index_state > 0;
    source_archive_index_state = -1;
    source_archive_index_count = 0;
    if (!source_archive)
        return 0;
    size_t capacity = 0;
    for (size_t off = 0; off <= archive_size && archive_size - off >= 512;) {
        const unsigned char *header = source_archive + off;
        if (!*header)
            break;
        size_t size, expected, name_len = 0, prefix_len = 0;
        while (name_len < 100 && header[name_len]) name_len++;
        while (prefix_len < 155 && header[345 + prefix_len]) prefix_len++;
        if (name_len == 100 || prefix_len == 155 ||
            memcmp(header + 257, "ustar", 5) ||
            octal(header + 124, 12, &size) ||
            octal(header + 148, 8, &expected) ||
            size > archive_size - off - 512)
            goto fail;
        size_t checksum = 0;
        for (unsigned i = 0; i < 512; i++)
            checksum += i >= 148 && i < 156 ? ' ' : header[i];
        if (checksum != expected)
            goto fail;
        if ((header[156] == '0' || !header[156]) && name_len) {
            size_t prefix_bytes = prefix_len ? prefix_len + 1 : 0;
            if (prefix_bytes + name_len >= sizeof(source_archive_index[0].path))
                goto fail;
            if (source_archive_index_count == capacity) {
                size_t next = capacity ? capacity * 2 : 256;
                if (next > SIZE_MAX / sizeof(*source_archive_index))
                    goto fail;
                struct source_archive_entry *grown = realloc(
                    source_archive_index, next * sizeof(*source_archive_index));
                if (!grown)
                    goto fail;
                source_archive_index = grown;
                capacity = next;
            }
            struct source_archive_entry *entry =
                &source_archive_index[source_archive_index_count++];
            size_t path_len = 0;
            if (prefix_len) {
                memcpy(entry->path, header + 345, prefix_len);
                entry->path[prefix_len] = '/';
                path_len = prefix_len + 1;
            }
            memcpy(entry->path + path_len, header, name_len);
            entry->path[path_len + name_len] = 0;
            entry->size = size;
            entry->data = header + 512;
        }
        if (size > SIZE_MAX - 511)
            goto fail;
        size_t padded = (size + 511) & ~(size_t)511;
        if (padded > archive_size - off - 512)
            goto fail;
        off += 512 + padded;
    }
    if (source_archive_index_count > 1)
        qsort(source_archive_index, source_archive_index_count,
              sizeof(*source_archive_index), source_archive_entry_compare);
    source_archive_index_state = 1;
    return 1;
fail:
    free(source_archive_index);
    source_archive_index = NULL;
    source_archive_index_count = 0;
    source_archive_index_state = -1;
    return 0;
}
static const unsigned char *source_find(const char *path, size_t *size) {
    char name[128];
    if (!size || normal_path(path, name) || !source_archive_index_build())
        return NULL;
    size_t lo = 0, hi = source_archive_index_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int order = strcmp(name, source_archive_index[mid].path);
        if (!order) {
            *size = source_archive_index[mid].size;
            return source_archive_index[mid].data;
        }
        if (order < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}
struct source_list_entry {
    char path[256];
    size_t size;
};
extern int zeal_redsea_file_at(uint64_t index, char *dst, size_t cap,
                               size_t *out_size, uint64_t *out_first);
extern int zeal_redsea_dir_exists(const char *name);
extern int zeal_redsea_dir_at(uint64_t index, char *dst, size_t cap,
                              size_t *out_size, uint64_t *out_first);
#define ZC_SOURCE_META_FILE ".ZCFS.META"
#define ZC_SOURCE_META_CAP 4096
struct source_overlay_entry {
    char name[96];
    size_t size;
    int status;
};
static struct source_list_entry source_list_cache[4096];
static struct source_overlay_entry source_overlay_cache[4096];
static size_t source_list_cache_count;
static size_t source_overlay_cache_count;
static int source_list_cache_ready;
static uint64_t source_list_cache_revision;
#define ZC_RAM_FILE_CAP 4096
#define ZC_RAM_FILE_MAX (256u * 1024u * 1024u)
struct zc_ram_file {
    char name[96];
    unsigned char *data;
    size_t size;
};
static struct zc_ram_file zc_ram_files[ZC_RAM_FILE_CAP];
static size_t zc_ram_file_count;
static int64_t zc_ram_find(const char *path) {
    char name[128];
    if (!path || strncmp(path, "ram:", 4) || normal_path(path + 4, name) ||
        !*name || strlen(name) > sizeof(zc_ram_files[0].name) - 1)
        return -1;
    for (size_t i = 0; i < zc_ram_file_count; i++)
        if (!strcmp(zc_ram_files[i].name, name))
            return (int64_t)i;
    return -1;
}
static const unsigned char *zc_ram_read(const char *path, size_t *size) {
    int64_t index = zc_ram_find(path);
    if (index < 0) return NULL;
    *size = zc_ram_files[index].size;
    return zc_ram_files[index].data;
}
static int zc_ram_write(const char *path, const char *data, size_t size) {
    char name[128];
    int64_t index;
    unsigned char *copy;
    if (!path || strncmp(path, "ram:", 4) || normal_path(path + 4, name) ||
        !*name || strlen(name) > sizeof(zc_ram_files[0].name) - 1 ||
        size > ZC_RAM_FILE_MAX || (!data && size))
        return -1;
    copy = malloc(size ? size : 1);
    if (!copy) return -1;
    if (size) memcpy(copy, data, size);
    index = zc_ram_find(path);
    if (index < 0) {
        if (zc_ram_file_count >= ZC_RAM_FILE_CAP) {
            free(copy);
            return -1;
        }
        index = (int64_t)zc_ram_file_count++;
        memcpy(zc_ram_files[index].name, name, strlen(name) + 1);
    } else {
        free(zc_ram_files[index].data);
    }
    zc_ram_files[index].data = copy;
    zc_ram_files[index].size = size;
    return 0;
}
static int zc_ram_dir_exists(const char *path) {
    char name[128], prefix[130];
    if (!path || strncmp(path, "ram:", 4) || normal_path(path + 4, name))
        return 0;
    if (!*name) return 1;
    size_t length = strlen(name);
    if (length + 1 >= sizeof(prefix)) return 0;
    memcpy(prefix, name, length);
    prefix[length] = '/';
    prefix[length + 1] = 0;
    for (size_t i = 0; i < zc_ram_file_count; i++)
        if (!strncmp(zc_ram_files[i].name, prefix, length + 1))
            return 1;
    return 0;
}
static void zc_ram_clear(void) {
    for (size_t i = 0; i < zc_ram_file_count; i++) {
        free(zc_ram_files[i].data);
        memset(&zc_ram_files[i], 0, sizeof(zc_ram_files[i]));
    }
    zc_ram_file_count = 0;
}
static int zc_ram_delete(const char *path) {
    int64_t index = zc_ram_find(path);
    if (index < 0) return -1;
    size_t i = (size_t)index;
    free(zc_ram_files[i].data);
    for (; i + 1 < zc_ram_file_count; i++)
        zc_ram_files[i] = zc_ram_files[i + 1];
    memset(&zc_ram_files[--zc_ram_file_count], 0, sizeof(zc_ram_files[0]));
    return 0;
}
static void source_list_cache_add(const char *path, size_t size) {
    size_t length = strlen(path);
    if (source_list_cache_count >=
            sizeof(source_list_cache) / sizeof(source_list_cache[0]) ||
        length + 1 > sizeof(source_list_cache[0].path))
        return;
    struct source_list_entry *entry =
        &source_list_cache[source_list_cache_count++];
    memcpy(entry->path, path, length + 1);
    entry->size = size;
}
static void source_list_cache_build(void) {
    char path[256];
    size_t size = 0;
    source_overlay_cache_count = 0;
    for (uint32_t index = 0;
         source_overlay_cache_count <
             sizeof(source_overlay_cache) / sizeof(source_overlay_cache[0]);
         index++) {
        char name[96];
        int status = zeal_zss_entry_at(index, name, sizeof(name), &size);
        if (!status)
            break;
        struct source_overlay_entry *entry =
            &source_overlay_cache[source_overlay_cache_count++];
        size_t length = strlen(name);
        memcpy(entry->name, name, length + 1);
        entry->size = size;
        entry->status = status;
    }
    source_list_cache_count = 0;
    if (source_archive) {
        for (size_t off = 0; off <= archive_size &&
                             archive_size - off >= 512;) {
            const unsigned char *h = source_archive + off;
            if (!*h) break;
            size_t n, check, name_len = 0, prefix_len = 0;
            while (name_len < 100 && h[name_len]) name_len++;
            while (prefix_len < 155 && h[345 + prefix_len]) prefix_len++;
            if (name_len == 100 || prefix_len == 155 ||
                memcmp(h + 257, "ustar", 5) ||
                octal(h + 124, 12, &n) || octal(h + 148, 8, &check) ||
                n > archive_size - off - 512)
                break;
            size_t sum = 0;
            for (unsigned i = 0; i < 512; i++)
                sum += i >= 148 && i < 156 ? ' ' : h[i];
            if (sum != check) break;
            if (h[156] == '0' || !h[156]) {
                size_t total_len = name_len + (prefix_len ? prefix_len + 1 : 0);
                if (total_len + 1 > sizeof(path)) break;
                if (prefix_len) {
                    memcpy(path, h + 345, prefix_len);
                    path[prefix_len] = '/';
                }
                memcpy(path + (prefix_len ? prefix_len + 1 : 0), h, name_len);
                path[total_len] = 0;
                const char *native_path = path[0] == '/' ? path + 1 : path;
                int status = 0;
                size_t native_size = 0;
                for (size_t i = 0; i < source_overlay_cache_count; i++) {
                    if (!strcmp(source_overlay_cache[i].name, native_path)) {
                        status = source_overlay_cache[i].status;
                        native_size = source_overlay_cache[i].size;
                        break;
                    }
                }
                if (status != -3 && strcmp(native_path, ZC_SOURCE_META_FILE)) {
                    size = status == 1 ? native_size : n;
                    source_list_cache_add(path, size);
                }
            }
            if (n > SIZE_MAX - 511) break;
            size_t padded = (n + 511) & ~(size_t)511;
            if (padded > archive_size - off - 512) break;
            off += 512 + padded;
        }
    }
    for (size_t index = 0; index < source_overlay_cache_count; index++) {
        const struct source_overlay_entry *overlay =
            &source_overlay_cache[index];
        if (overlay->status != 1 ||
            !strcmp(overlay->name, ZC_SOURCE_META_FILE))
            continue;
        size_t native_length = strlen(overlay->name);
        if (native_length + 1 > sizeof(path)) continue;
        memcpy(path, overlay->name, native_length + 1);
        size_t archive_size = 0;
        if (!source_find(path, &archive_size))
            source_list_cache_add(path, overlay->size);
    }
    source_list_cache_ready = 1;
    source_list_cache_revision = zeal_zss_catalog_revision();
}
static void source_list_cache_ensure(void) {
    if (!source_list_cache_ready ||
        source_list_cache_revision != zeal_zss_catalog_revision())
        source_list_cache_build();
}
static int64_t host_source_file_at(int64_t *a) {
    if (a[0] < 0 || a[2] <= 0)
        return 0;
    if (a[0] == 0 || !source_list_cache_ready ||
        source_list_cache_revision != zeal_zss_catalog_revision())
        source_list_cache_build();
    if ((uint64_t)a[0] >= source_list_cache_count)
        return 0;
    const struct source_list_entry *entry = &source_list_cache[a[0]];
    size_t length = strlen(entry->path);
    if (length + 1 > (size_t)a[2])
        return 0;
    memcpy((char *)(uintptr_t)a[1], entry->path, length + 1);
    if (a[3])
        *(int64_t *)(uintptr_t)a[3] = (int64_t)entry->size;
    return 1;
}
static int64_t host_ram_file_at(int64_t *a) {
    if (a[0] < 0 || a[2] <= 0 || (uint64_t)a[0] >= zc_ram_file_count)
        return 0;
    const struct zc_ram_file *entry = &zc_ram_files[a[0]];
    size_t name_len = strlen(entry->name);
    if (name_len + 6 > (size_t)a[2]) return 0;
    memcpy((char *)(uintptr_t)a[1], "ram:/", 5);
    memcpy((char *)(uintptr_t)a[1] + 5, entry->name, name_len + 1);
    if (a[3]) *(int64_t *)(uintptr_t)a[3] = (int64_t)entry->size;
    return 1;
}
static int64_t host_ram_volume_format(int64_t *a) {
    (void)a;
    zc_ram_clear();
    return 1;
}
static int64_t host_virtual_file_delete(int64_t *a) {
    char path[134];
    if (guest_path((const char *)(uintptr_t)a[0], path)) return 0;
    if (!strncmp(path, "ram:", 4)) return zc_ram_delete(path) == 0;
    size_t path_len = strlen(path);
    int source_code = path_len >= 3 && path[path_len - 3] == '.' &&
                      (path[path_len - 2] == 'Z' || path[path_len - 2] == 'z') &&
                      (path[path_len - 1] == 'C' || path[path_len - 1] == 'c');
    /* Match FileWrite routing: .ZC lives in the native source store, while
     * ordinary D: data uses the mounted filesystem writer. */
    if (!strncmp(path, "disk:", 5) && !source_code) {
        if (file_writer) return file_deleter && file_deleter(path, 0) == 0;
    } else if (file_writer && !source_code) {
        return file_deleter && file_deleter(path, 0) == 0;
    }
    char name[128];
    const char *source = !strncmp(path, "disk:", 5) ? path + 5 : path;
    if (normal_path(source, name) || !*name) return 0;
    int status = zeal_zss_delete(name);
    return status == 0 || status == -4;
}
static int64_t host_virtual_dir_delete(int64_t *a) {
    char path[134];
    if (guest_path((const char *)(uintptr_t)a[0], path) || !file_writer ||
        !file_deleter)
        return 0;
    return file_deleter(path, 1) == 0;
}
static int64_t host_redsea_file_at(int64_t *a) {
    size_t size = 0;
    uint64_t first = 0;
    if (a[0] < 0 || a[2] <= 0)
        return 0;
    if (!zeal_redsea_file_at((uint64_t)a[0], (char *)(uintptr_t)a[1],
                             (size_t)a[2], &size, &first))
        return 0;
    if (a[3])
        *(int64_t *)(uintptr_t)a[3] = (int64_t)size;
    if (a[4])
        *(int64_t *)(uintptr_t)a[4] = (int64_t)first;
    return 1;
}
static int64_t host_redsea_dir_at(int64_t *a) {
    size_t size = 0;
    uint64_t first = 0;
    if (a[0] < 0 || a[2] <= 0) return 0;
    if (!zeal_redsea_dir_at((uint64_t)a[0], (char *)(uintptr_t)a[1],
                            (size_t)a[2], &size, &first))
        return 0;
    if (a[3]) *(int64_t *)(uintptr_t)a[3] = (int64_t)size;
    if (a[4]) *(int64_t *)(uintptr_t)a[4] = (int64_t)first;
    return 1;
}
static int64_t host_source_volume_stats(int64_t *a) {
    if (!a[0] || !a[1]) return 0;
    return zeal_zss_volume_stats((uint64_t *)(uintptr_t)a[0],
                                 (uint64_t *)(uintptr_t)a[1]);
}
static int64_t host_raw_disk_sectors(int64_t *a) {
    (void)a;
    return (int64_t)zc_raw_disk_sectors();
}
static int64_t host_raw_disk_read(int64_t *a) {
    if (!a[0] || a[1] < 0 || a[2] <= 0)
        return 0;
    return zc_raw_disk_read((void *)(uintptr_t)a[0], (uint64_t)a[1],
                            (uint64_t)a[2]);
}
static int64_t host_raw_disk_write(int64_t *a) {
    if (!a[0] || a[1] < 0 || a[2] <= 0)
        return 0;
    return zc_raw_disk_write((const void *)(uintptr_t)a[0], (uint64_t)a[1],
                             (uint64_t)a[2]);
}
static int64_t host_raw_redsea_geometry(int64_t *a) {
    return zc_raw_redsea_geometry((uint64_t *)(uintptr_t)a[0],
                                  (uint64_t *)(uintptr_t)a[1]);
}
static int source_dir_exists(const char *path) {
    char name[128];
    char prefix[130];
    if (!path || normal_path(path, name))
        return 0;
    if (!*name)
        return 1;
    size_t name_len = strlen(name);
    if (name_len + 1 >= sizeof(prefix))
        return 0;
    memcpy(prefix, name, name_len);
    prefix[name_len] = '/';
    prefix[name_len + 1] = 0;
    if (source_archive) {
        for (size_t off = 0; off <= archive_size && archive_size - off >= 512;) {
            const unsigned char *h = source_archive + off;
            if (!*h) break;
            size_t n, check;
            if (!memchr(h, 0, 100) || memcmp(h + 257, "ustar", 5) ||
                octal(h + 124, 12, &n) || octal(h + 148, 8, &check) ||
                n > archive_size - off - 512)
                break;
            size_t sum = 0;
            for (unsigned i = 0; i < 512; i++)
                sum += i >= 148 && i < 156 ? ' ' : h[i];
            if (sum != check) break;
            if (h[156] == '5') {
                size_t dir_len = strlen((const char *)h);
                if (!strcmp(name, (const char *)h) ||
                    (dir_len == name_len + 1 && h[name_len] == '/' &&
                     !memcmp(name, h, name_len)))
                    return 1;
            }
            if (n > SIZE_MAX - 511) break;
            size_t padded = (n + 511) & ~(size_t)511;
            if (padded > archive_size - off - 512) break;
            off += 512 + padded;
        }
    }
    source_list_cache_ensure();
    for (size_t i = 0; i < source_list_cache_count; i++)
        if (!strncmp(source_list_cache[i].path, prefix, name_len + 1))
            return 1;
    return zeal_redsea_dir_exists(name);
}
static int64_t host_file_dir_exists(int64_t *a) {
    char path[134];
    if (guest_path((const char *)(uintptr_t)a[0], path))
        return 0;
    if (!strncmp(path, "ram:", 4))
        return zc_ram_dir_exists(path);
    return source_dir_exists(path + (!strncmp(path, "disk:", 5) ? 5 : 0));
}

struct zc_source_meta_entry {
    char path[96];
    uint16_t attr;
    uint64_t datetime;
};
static struct zc_source_meta_entry zc_source_meta[ZC_SOURCE_META_CAP];
static size_t zc_source_meta_count;
static int zc_source_meta_loaded;
static int zc_source_meta_hex(const char *text, uint64_t *value) {
    uint64_t result = 0;
    if (!text || !*text || !value) return -1;
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        unsigned digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else return -1;
        result = (result << 4) | digit;
    }
    *value = result;
    return 0;
}
static int zc_source_meta_path(const char *guest, char out[96]) {
    char normalized[134];
    if (guest_path(guest, normalized) || !normalized[0] ||
        !strncmp(normalized, "disk:", 5) ||
        !strncmp(normalized, "ram:", 4))
        return -1;
    const char *name = normalized[0] == '/' ? normalized + 1 : normalized;
    size_t length = strlen(name);
    if (!length || length > sizeof(zc_source_meta[0].path) - 1)
        return -1;
    memcpy(out, name, length + 1);
    return 0;
}
static void zc_source_meta_load(void) {
    size_t length = 0, got = 0;
    char *data;
    zc_source_meta_loaded = 1;
    zc_source_meta_count = 0;
    if (!disk_reader || disk_reader(ZC_SOURCE_META_FILE, NULL, 0, &length) ||
        !length || length > ZC_SOURCE_META_CAP * 128u)
        return;
    data = malloc(length + 1);
    if (!data || disk_reader(ZC_SOURCE_META_FILE, data, length + 1, &got) ||
        got != length) {
        free(data);
        return;
    }
    data[length] = 0;
    char *line = strchr(data, '\n');
    if (!line || (size_t)(line - data) != 7 || memcmp(data, "ZCFS1\t1", 7)) {
        free(data);
        return;
    }
    line++;
    while (*line && zc_source_meta_count < ZC_SOURCE_META_CAP) {
        char *end = strchr(line, '\n');
        if (!end) break;
        *end = 0;
        char *attr_text = strrchr(line, '\t');
        char *date_text = attr_text ? strrchr(line, '\t') : NULL;
        /* Records are path<TAB>date<TAB>attr; split from the right so paths
         * remain unambiguous even if future filename rules permit tabs. */
        if (attr_text) {
            *attr_text = 0;
            date_text = strrchr(line, '\t');
        }
        if (date_text) {
            *date_text++ = 0;
            attr_text++;
            uint64_t datetime, attr;
            size_t path_len = strlen(line);
            if (path_len && path_len < sizeof(zc_source_meta[0].path) &&
                !zc_source_meta_hex(date_text, &datetime) &&
                !zc_source_meta_hex(attr_text, &attr) && attr <= UINT16_MAX) {
                struct zc_source_meta_entry *entry =
                    &zc_source_meta[zc_source_meta_count++];
                memcpy(entry->path, line, path_len + 1);
                entry->datetime = datetime;
                entry->attr = (uint16_t)attr;
            }
        }
        line = end + 1;
    }
    free(data);
}
static int zc_source_meta_save(void) {
    if (!disk_writer) return -1;
    size_t capacity = 16 + zc_source_meta_count * 128u;
    char *data = malloc(capacity);
    if (!data) return -1;
    size_t used = (size_t)snprintf(data, capacity, "ZCFS1\t1\n");
    for (size_t i = 0; i < zc_source_meta_count; i++) {
        const struct zc_source_meta_entry *entry = &zc_source_meta[i];
        int n = snprintf(data + used, capacity - used, "%s\t%016llX\t%04X\n",
                         entry->path,
                         (unsigned long long)entry->datetime,
                         (unsigned)entry->attr);
        if (n < 0 || (size_t)n >= capacity - used) {
            free(data);
            return -1;
        }
        used += (size_t)n;
    }
    int result = disk_writer(ZC_SOURCE_META_FILE, data, used);
    free(data);
    return result;
}
static int64_t host_source_meta_get(int64_t *a) {
    char path[96];
    if (!a[0] || !a[1] || !a[2] ||
        zc_source_meta_path((const char *)(uintptr_t)a[0], path))
        return 0;
    if (!zc_source_meta_loaded) zc_source_meta_load();
    for (size_t i = 0; i < zc_source_meta_count; i++)
        if (!strcmp(zc_source_meta[i].path, path)) {
            *(uint16_t *)(uintptr_t)a[1] = zc_source_meta[i].attr;
            *(uint64_t *)(uintptr_t)a[2] = zc_source_meta[i].datetime;
            return 1;
        }
    return 0;
}
static int64_t host_source_meta_set(int64_t *a) {
    char path[96];
    if (!a[0] || zc_source_meta_path((const char *)(uintptr_t)a[0], path))
        return 0;
    if (!zc_source_meta_loaded) zc_source_meta_load();
    size_t i;
    for (i = 0; i < zc_source_meta_count; i++)
        if (!strcmp(zc_source_meta[i].path, path))
            break;
    size_t previous_count = zc_source_meta_count;
    struct zc_source_meta_entry previous;
    if (i < previous_count)
        previous = zc_source_meta[i];
    if (i == zc_source_meta_count) {
        if (i >= ZC_SOURCE_META_CAP) return 0;
        memcpy(zc_source_meta[i].path, path, strlen(path) + 1);
        zc_source_meta_count++;
    }
    zc_source_meta[i].attr = (uint16_t)a[1];
    zc_source_meta[i].datetime = (uint64_t)a[2];
    if (zc_source_meta_save() == 0)
        return 1;
    if (i < previous_count)
        zc_source_meta[i] = previous;
    else
        zc_source_meta_count = previous_count;
    return 0;
}
static int64_t host_source_writable(int64_t *a) {
    char path[134];
    if (guest_path((const char *)(uintptr_t)a[0], path)) return 0;
    if (!strncmp(path, "ram:", 4))
        return !strncmp(path, "ram:/", 5) && path[5] != 0;
    const char *name = path + (!strncmp(path, "disk:", 5) ? 6 : 1);
    return *name && strlen(name) <= 95 && zeal_zss_writable();
}
static int disk_name(const char *path, char name[128]) {
    if (strncmp(path, "disk:", 5) || normal_path(path + 5, name)) return -1;
    size_t n = strlen(name);
    if (!n || n > 95) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 33 || c > 126 || c == ':' || c == '\\') return -1;
    }
    return 0;
}
static char *disk_copy(const char *path, size_t *length, int *tombstoned) {
    char name[128];
    size_t n = 0, got = 0;
    if (tombstoned)
        *tombstoned = 0;
    if (disk_name(path, name) || !disk_reader)
        return NULL;
    int status = disk_reader(name, NULL, 0, &n);
    if (status == -3 && tombstoned)
        *tombstoned = 1;
    if (status || n > 8u * 1024u * 1024u)
        return NULL;
    char *src = malloc(n + 1);
    /* DolDoc files carry packed resources after their text NUL. Callers use
     * the explicit length; retain the final sentinel without rejecting the
     * document's binary bytes or falling back to an older archive copy. */
    if (!src || disk_reader(name, src, n + 1, &got) || got != n) {
        free(src);
        return NULL;
    }
    src[n] = 0;
    *length = n;
    return src;
}
static int64_t host_source_has_override(int64_t *a) {
    char disk_path[139] = "disk:";
    char *path = disk_path + 5;
    if (guest_path((const char *)(uintptr_t)a[0], path) || path[0] != '/')
        return 0;
    size_t saved_size = 0, bundled_size = 0;
    char *saved = disk_copy(disk_path, &saved_size, NULL);
    if (!saved)
        return 0;
    const unsigned char *bundled = source_find(path, &bundled_size);
    int changed = !bundled || saved_size != bundled_size ||
                  memcmp(saved, bundled, saved_size) != 0;
    free(saved);
    return changed;
}
static const unsigned char *source_file_find(const char *path, size_t *length,
                                              char **owned) {
    const unsigned char *data;
    int tombstoned = 0;
    *owned = NULL;
    if (!path)
        return NULL;
    if (!strncmp(path, "ram:", 4))
        return zc_ram_read(path, length);
    if (!strncmp(path, "disk:", 5)) {
        *owned = disk_copy(path, length, NULL);
        return (const unsigned char *)*owned;
    }
    // Absolute ZealOS paths refer to the writable source volume first, then
    // fall back to the bundled source archive. This lets Ed reopen saved edits
    // instead of silently displaying the original bundled copy.
    char name[128];
    if (!normal_path(path, name) && strlen(name) <= 95) {
        char disk_path[101] = "disk:";
        memcpy(disk_path + 5, name, strlen(name) + 1);
        *owned = disk_copy(disk_path, length, &tombstoned);
        if (*owned)
            return (const unsigned char *)*owned;
        if (tombstoned)
            return NULL;
    }
    data = source_find(path, length);
    return data;
}
static int64_t host_file_read(int64_t *a) {
    char path[134];
    size_t length = 0;
    char *owned = NULL;
    if (a[1]) *(int64_t *)(uintptr_t)a[1] = 0;
    if (a[2]) *(int64_t *)(uintptr_t)a[2] = 0;
    if (guest_path((const char *)(uintptr_t)a[0], path))
        return 0;
    const unsigned char *data = source_file_find(path, &length, &owned);
    if (strstr(path, "DataBaseDemo.BIN"))
        printf("zc: db FileRead path=%s size=%lu first=%02x%02x%02x%02x\n",
               path, (unsigned long)length,
               data && length > 0 ? data[0] : 0,
               data && length > 1 ? data[1] : 0,
               data && length > 2 ? data[2] : 0,
               data && length > 3 ? data[3] : 0);
    if (!data || length > INT64_MAX || length == SIZE_MAX) {
        free(owned);
        return 0;
    }
    CHeapCtrl *owner = guest_task_bound ? &guest_fibers[guest_current].heap_owner : &data_heap;
    char *contents = __AIWNIOS_MAlloc(length + 1, owner);
    if (!contents) {
        free(owned);
        return 0;
    }
    memcpy(contents, data, length);
    contents[length] = 0;
    if (a[1]) *(int64_t *)(uintptr_t)a[1] = (int64_t)length;
    free(owned);
    return (int64_t)(uintptr_t)contents;
}
static int64_t host_file_write(int64_t *a) {
    char path[134];
    const char *src = (const char *)(uintptr_t)a[1];
    int64_t length = a[2];
    if (guest_path((const char *)(uintptr_t)a[0], path) ||
        (!src && length) || length < 0)
        return -1;
    if (!strncmp(path, "ram:", 4))
        return zc_ram_write(path, src, (size_t)length) ? -1 : length;
    int64_t result;
    size_t path_len = strlen(path);
    int source_file = path_len >= 3 && path[path_len - 3] == '.' &&
                      (path[path_len - 2] == 'Z' || path[path_len - 2] == 'z') &&
                      (path[path_len - 1] == 'C' || path[path_len - 1] == 'c');
    if (file_writer && !source_file) {
        /* Archive directories are visible to FileFind and Cd even when the
         * writable RedSea tree does not contain them yet. Materialize those
         * existing directories before writing ordinary files beneath them. */
        char parent[134];
        size_t start = !strncmp(path, "disk:", 5) ? 5 : 0;
        if (path[start] == '/') start++;
        for (size_t i = start; path[i]; i++) {
            if (path[i] != '/') continue;
            memcpy(parent, path, i);
            parent[i] = 0;
            const char *name = parent + (!strncmp(parent, "disk:", 5) ? 5 : 0);
            while (*name == '/') name++;
            if (!*name || zeal_redsea_dir_exists(name) || !source_dir_exists(name))
                continue;
            if (i + 5 >= sizeof(parent)) return -1;
            memcpy(parent + i, "/.DIR", 6);
            if (file_writer(parent, "DIR", 3, 0, 0) < 0) {
                parent[i] = 0;
                if (!zeal_redsea_dir_exists(name)) return -1;
            }
        }
        result = file_writer(path, src, (size_t)length, (uint64_t)a[3],
                             (uint16_t)a[4]);
    } else {
        if (!disk_writer) return -1;
        result = disk_writer(path, src, (size_t)length);
    }
    if (strstr(path, "DataBaseDemo.BIN"))
        printf("zc: db FileWrite path=%s size=%ld first=%02x%02x%02x%02x result=%d\n",
               path, (long)length, (unsigned char)src[0],
               length > 1 ? (unsigned char)src[1] : 0,
               length > 2 ? (unsigned char)src[2] : 0,
               length > 3 ? (unsigned char)src[3] : 0, result);
    if (result < 0) return -1;
    /* Source-bank writes report status; normal FileWrite returns the number
     * of bytes written in this host fallback. RedSea's callback returns the
     * allocated cluster, matching the guest API. */
    return (file_writer && !source_file) ? result : length;
}
static int64_t host_doc_input_bytes(int64_t *a) {
    if (a[1] < 0 || a[1] > DATA_BYTES || (!a[0] && a[1]) || !a[2])
        guest_raise(GUEST_EXCEPT_COMPILER);
    unsigned char *owned = NULL;
    size_t size = (size_t)a[1];
    if (doc_bytes_normalize((const unsigned char *)(uintptr_t)a[0], size,
                            &owned, &size) < 0) {
        zc_output("invalid or truncated DolDoc binary resources\n");
        guest_raise(GUEST_EXCEPT_COMPILER);
    }
    *(int64_t *)(uintptr_t)a[2] = (int64_t)size;
    return (int64_t)(uintptr_t)owned;
}
FILE *fopen(const char *path, const char *mode) {
    if (strcmp(mode, "rb") && strcmp(mode, "r"))
        return NULL;
    const char *requested = path;
    /* The compiler already qualifies ordinary include names against their
     * source file. Only expand guest home/drive aliases here, so those names
     * work in #include as well as FileRead/ExeFile without double-joining cwd. */
    char resolved[134];
    if (guest_home_suffix(path) || !strncmp(path, "::", 2) || !strncmp(path, "~:", 2)) {
        /* A missing home directory must not prevent a source include from
         * reaching its root-level fallback (for example ~/HomeLocalize). */
        if (!guest_path(path, resolved))
            path = resolved;
    }
    size_t n;
    char *owned = NULL;
    const unsigned char *data;
    if (!strncmp(path, "disk:", 5)) {
        owned = disk_copy(path, &n, NULL);
        data = (const unsigned char *)owned;
    } else {
        data = source_file_find(path, &n, &owned);
        /* The stock account setup scripts include optional home overrides,
         * then fall back to the corresponding root-level source file. Honor
         * that convention for compiler includes when the home copy is absent. */
        if (!data && guest_home_dir_ptr && *guest_home_dir_ptr &&
            path[0] == '/') {
            const char *home = *guest_home_dir_ptr;
            size_t home_len = strlen(home);
            if (home_len && !strncmp(path, home, home_len) &&
                path[home_len] == '/') {
                char root_path[134];
                size_t suffix_len = strlen(path + home_len + 1);
                if (suffix_len + 2 <= sizeof(root_path)) {
                    root_path[0] = '/';
                    memcpy(root_path + 1, path + home_len + 1,
                           suffix_len + 1);
                    data = source_file_find(root_path, &n, &owned);
                }
            }
        }
        /* A stock include such as "~/HomeLocalize" means “use the home
         * override, or the root-level default if there is no override.” Keep
         * the original spelling because path above has already been expanded. */
        if (!data) {
            const char *home_suffix = guest_home_suffix(requested);
            if (home_suffix && *home_suffix == '/')
                data = source_file_find(home_suffix, &n, &owned);
        }
    }
    if (!data)
        return NULL;
    for (unsigned i = 0; i < 16; i++)
        if (!files[i].used) {
            files[i] = (FILE){.data = (const char *)data, .owned = owned, .size = n, .used = 1};
            return &files[i];
        }
    free(owned);
    return NULL;
}
int fclose(FILE *f) {
    free(f->owned);
    f->owned = NULL;
    f->used = 0;
    return 0;
}
int fseek(FILE *f, long off, int whence) {
    int64_t base = whence == SEEK_SET   ? 0
                   : whence == SEEK_CUR ? (int64_t)f->pos
                   : whence == SEEK_END ? (int64_t)f->size
                                        : -1;
    if (base < 0 || off < -base || off > (int64_t)f->size - base)
        return -1;
    f->pos = (size_t)(base + off);
    return 0;
}
long ftell(FILE *f) { return (long)f->pos; }
size_t fread(void *d, size_t w, size_t n, FILE *f) {
    if (!w)
        return 0;
    size_t avail = (f->size - f->pos) / w;
    if (n > avail)
        n = avail;
    memcpy(d, f->data + f->pos, n * w);
    f->pos += n * w;
    return n;
}

static CHeapCtrl *guest_task_record_owner(void *task) {
    uintptr_t p = (uintptr_t)task;
    int arena = (p >= (uintptr_t)data_arena + sizeof(struct block) &&
                 p < (uintptr_t)data_arena + DATA_BYTES) ||
                (p >= (uintptr_t)code_arena + sizeof(struct block) &&
                 p < (uintptr_t)code_arena + CODE_BYTES);
    if (!arena || p % 16)
        return NULL;
    struct block *b = (struct block *)task - 1;
    if (b->magic != BLOCK_MAGIC || !b->used || b->requested < 12 ||
        b->size < 16 || memcmp((unsigned char *)task + 8, "TskS", 4))
        return NULL;
    for (unsigned i = 0; i < GUEST_TASKS; i++) {
        struct guest_fiber *f = &guest_fibers[i];
        if (f->state != GUEST_UNUSED && b->owner == &f->heap_owner)
            return b->owner;
    }
    return NULL;
}
static CHeapCtrl *guest_allocation_owner(int64_t selector) {
    /* The bootstrap compiler task uses the bridge's process-wide heaps. Keep
     * an explicit Fs->code_heap allocation in the code arena even before the
     * guest task scheduler is bound (for example, the serial ZealC prompt). */
    if ((void *)(uintptr_t)selector == &data_heap)
        return &data_heap;
    if ((void *)(uintptr_t)selector == &code_heap)
        return &code_heap;
    if (guest_task_bound) {
        if (!selector)
            return &guest_fibers[guest_current].heap_owner;
        for (unsigned i = 0; i < GUEST_TASKS; i++) {
            struct guest_fiber *f = &guest_fibers[i];
            if (f->state == GUEST_RUNNABLE &&
                ((void *)(uintptr_t)selector == f->words ||
                 (void *)(uintptr_t)selector == f->heap_words ||
                 (void *)(uintptr_t)selector == &f->compiler_task ||
                 /* The guest's MAlloc(count, task) wrapper passes task->heap
                  * to the host binding. Fs points at this fiber's compiler
                  * task while its guest code runs, so translate that heap
                  * selector back to the fiber's guest-owned heap. */
                 (void *)(uintptr_t)selector == &f->compiler_heap))
                return &f->heap_owner;
            if ((void *)(uintptr_t)selector == &f->compiler_code_heap ||
                (void *)(uintptr_t)selector == f->code_heap_words)
                return i ? &f->compiler_code_heap : &code_heap;
        }
        CHeapCtrl *owner = guest_task_record_owner((void *)(uintptr_t)selector);
        if (owner)
            return owner;
        zc_fail("allocation target is not a live guest task or heap");
    }
    return &data_heap;
}
static int64_t host_malloc(int64_t *a) {
    return (int64_t)(uintptr_t)arena_alloc(
        a[0], guest_allocation_owner(a[1]),
        (uintptr_t)__builtin_return_address(0));
}
static int64_t host_task_fpu_init(int64_t *a) {
    void *fpu = (void *)(uintptr_t)a[0];
    if (!fpu || (uintptr_t)fpu % 16 || get_block(fpu)->requested < 512)
        zc_fail("TaskInit FPU buffer is invalid");
    /* ARM64 has no ZealOS x86 FX state image at SYS_FIXED_AREA. The bridge
     * keeps the legacy record zeroed until native per-task FP state exists. */
    memset(fpu, 0, 512);
    return 0;
}
static int64_t host_task_str_new(int64_t *a) {
    const char *src = (const char *)(uintptr_t)a[0];
    if (!src)
        zc_fail("TaskInit directory string is null");
    size_t len = strlen(src);
    if (len >= DATA_BYTES)
        zc_fail("TaskInit directory string is too large");
    char *dst = arena_alloc((int64_t)len + 1, guest_allocation_owner(a[1]),
                            (uintptr_t)__builtin_return_address(0));
    memcpy(dst, src, len + 1);
    return (int64_t)(uintptr_t)dst;
}
static int64_t host_system_task(int64_t *a) {
    (void)a;
    if (!guest_task_bound)
        return 0;
    unsigned i = guest_fibers[GUEST_SYSTEM].state == GUEST_RUNNABLE ? GUEST_SYSTEM : 0;
    return (int64_t)(uintptr_t)guest_fibers[i].words;
}
static int64_t host_sqrt(int64_t *a) {
    return (int64_t)hc_builtin_sqrt((uint64_t)a[0]);
}
static int64_t host_ceil(int64_t *a) {
    uint64_t bits = (uint64_t)a[0];
    unsigned exp = (unsigned)((bits >> 52) & 0x7ff);
    uint64_t magnitude = bits & UINT64_C(0x7fffffffffffffff);
    /* Already integral, infinity or NaN. Preserve their payload/sign bits. */
    if (exp >= 1023 + 52 || !magnitude)
        return (int64_t)bits;
    if (exp < 1023)
        return (int64_t)((bits >> 63) ? UINT64_C(0x8000000000000000)
                                      : UINT64_C(0x3ff0000000000000));
    uint64_t mask = (UINT64_C(1) << (1023 + 52 - exp)) - 1;
    if (!(bits & mask))
        return (int64_t)bits;
    if (!(bits >> 63))
        bits += mask;
    return (int64_t)(bits & ~mask);
}
static int64_t host_floor(int64_t *a) {
    uint64_t bits = (uint64_t)a[0];
    unsigned exp = (unsigned)((bits >> 52) & 0x7ff);
    uint64_t magnitude = bits & UINT64_C(0x7fffffffffffffff);
    /* Preserve integral values, infinities, and NaN payloads. */
    if (exp >= 1023 + 52 || !magnitude)
        return (int64_t)bits;
    if (exp < 1023)
        return (int64_t)((bits >> 63) ? UINT64_C(0xbff0000000000000) : 0);
    uint64_t mask = (UINT64_C(1) << (1023 + 52 - exp)) - 1;
    if (!(bits & mask))
        return (int64_t)bits;
    if (bits >> 63)
        bits += mask;
    return (int64_t)(bits & ~mask);
}
static int64_t host_sign_f64(int64_t *a) {
    uint64_t bits = (uint64_t)a[0];
    uint64_t magnitude = bits & UINT64_C(0x7fffffffffffffff);
    if (!magnitude || ((magnitude >> 52) == 0x7ff &&
                       (magnitude & UINT64_C(0x000fffffffffffff))))
        return 0;
    return (int64_t)((bits >> 63) ? UINT64_C(0xbff0000000000000)
                                  : UINT64_C(0x3ff0000000000000));
}
static int64_t host_exp(int64_t *a) {
    return (int64_t)hc_builtin_exp((uint64_t)a[0]);
}
static int64_t host_sin_f64(int64_t *a) {
    return (int64_t)hc_builtin_sin((uint64_t)a[0]);
}
static int64_t host_cos_f64(int64_t *a) {
    return (int64_t)hc_builtin_cos((uint64_t)a[0]);
}
static int64_t host_arg_f64(int64_t *a) {
    return (int64_t)hc_builtin_arg((uint64_t)a[0], (uint64_t)a[1]);
}
static int64_t host_wrap_f64(int64_t *a) {
    return (int64_t)hc_builtin_wrap2((uint64_t)a[0], (uint64_t)a[1]);
}
static double host_f64_from_bits(uint64_t bits) {
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}
static uint64_t host_f64_to_bits(double value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}
static int64_t host_round_f64(int64_t *a) {
    double input = host_f64_from_bits((uint64_t)a[0]), result;
    /* Match the original default x87 rounding: nearest, ties to even. */
    __asm__ volatile("frintn %d0, %d1" : "=w"(result) : "w"(input));
    return (int64_t)host_f64_to_bits(result);
}
/* Freestanding natural log for the pinned _LN import. Reduce x=2^e*m
 * to sqrt(1/2)<=m<=sqrt(2), then ln(m)=2*(z+z^3/3+...). The fixed
 * series is below binary64 precision; no hosted libm or x87 is required. */
static int64_t host_ln(int64_t *a) {
    uint64_t bits = (uint64_t)a[0], magnitude = bits & UINT64_C(0x7fffffffffffffff);
    if (magnitude > UINT64_C(0x7ff0000000000000))
        return (int64_t)(bits | UINT64_C(0x0008000000000000));
    if (!magnitude)
        return (int64_t)UINT64_C(0xfff0000000000000);
    if (bits >> 63)
        return (int64_t)UINT64_C(0x7ff8000000000000);
    if (magnitude == UINT64_C(0x7ff0000000000000))
        return (int64_t)bits;
    int exponent = 0;
    if (!(bits >> 52)) {
        bits = host_f64_to_bits(host_f64_from_bits(bits) * 0x1p52);
        exponent = -52;
    }
    exponent += (int)(bits >> 52) - 1023;
    double m = host_f64_from_bits((bits & UINT64_C(0x000fffffffffffff)) |
                                 UINT64_C(0x3ff0000000000000));
    /* Center on 1 so values just below 1 do not subtract two ln(2)s. */
    if (m > 0x1.6a09e667f3bcdp0) {
        m *= 0.5;
        exponent++;
    }
    double z = (m - 1.0) / (m + 1.0), z2 = z * z, term = z, sum = z;
    for (unsigned n = 3; n <= 51; n += 2) {
        term *= z2;
        sum += term / (double)n;
    }
    return (int64_t)host_f64_to_bits(2.0 * sum + exponent * 0x1.62e42fefa39efp-1);
}
static int64_t host_log10(int64_t *a) {
    double value = host_f64_from_bits((uint64_t)host_ln(a));
    return (int64_t)host_f64_to_bits(value * 0x1.bcb7b1526e50ep-2);
}
static double host_sqrt_value(double value) {
    return host_f64_from_bits(hc_builtin_sqrt(host_f64_to_bits(value)));
}
/* KernelB's _D3_* imports use a pointer-based CD3 ABI.  The guest compiler's
 * C-symbol bridge passes each ZealOS word unchanged, including F64 bit
 * patterns, so keep these adapters word-oriented and preserve aliasing (for
 * example D3Add(&v, &v, &w)). */
typedef struct { double x, y, z; } host_cd3;
static int64_t host_d3_add(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *left = (const host_cd3 *)(uintptr_t)a[1];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[2];
    double x = left->x + right->x, y = left->y + right->y,
           z = left->z + right->z;
    out->x = x; out->y = y; out->z = z;
    return a[0];
}
static int64_t host_d3_add_equ(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[1];
    out->x += right->x; out->y += right->y; out->z += right->z;
    return a[0];
}
static int64_t host_d3_copy(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *in = (const host_cd3 *)(uintptr_t)a[1];
    double x = in->x, y = in->y, z = in->z;
    out->x = x; out->y = y; out->z = z;
    return a[0];
}
static int64_t host_d3_cross(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *left = (const host_cd3 *)(uintptr_t)a[1];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[2];
    double x = left->y * right->z - left->z * right->y;
    double y = left->z * right->x - left->x * right->z;
    double z = left->x * right->y - left->y * right->x;
    out->x = x; out->y = y; out->z = z;
    return a[0];
}
static int64_t host_d3_dist_sqr(int64_t *a) {
    const host_cd3 *left = (const host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[1];
    double x = left->x - right->x, y = left->y - right->y,
           z = left->z - right->z;
    return (int64_t)host_f64_to_bits(x * x + y * y + z * z);
}
static int64_t host_d3_dist(int64_t *a) {
    return (int64_t)host_f64_to_bits(host_sqrt_value(
        host_f64_from_bits((uint64_t)host_d3_dist_sqr(a))));
}
static int64_t host_d3_div(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *in = (const host_cd3 *)(uintptr_t)a[1];
    double divisor = host_f64_from_bits((uint64_t)a[2]);
    double x = in->x / divisor, y = in->y / divisor, z = in->z / divisor;
    out->x = x; out->y = y; out->z = z;
    return a[0];
}
static int64_t host_d3_div_equ(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    double divisor = host_f64_from_bits((uint64_t)a[1]);
    out->x /= divisor; out->y /= divisor; out->z /= divisor;
    return a[0];
}
static int64_t host_d3_dot(int64_t *a) {
    const host_cd3 *left = (const host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[1];
    return (int64_t)host_f64_to_bits(left->x * right->x +
                                     left->y * right->y +
                                     left->z * right->z);
}
static int64_t host_d3_equ(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    out->x = host_f64_from_bits((uint64_t)a[1]);
    out->y = host_f64_from_bits((uint64_t)a[2]);
    out->z = host_f64_from_bits((uint64_t)a[3]);
    return a[0];
}
static int64_t host_d3_mul(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    double scale = host_f64_from_bits((uint64_t)a[1]);
    const host_cd3 *in = (const host_cd3 *)(uintptr_t)a[2];
    double x = scale * in->x, y = scale * in->y, z = scale * in->z;
    out->x = x; out->y = y; out->z = z;
    return a[0];
}
static int64_t host_d3_mul_equ(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    double scale = host_f64_from_bits((uint64_t)a[1]);
    out->x *= scale; out->y *= scale; out->z *= scale;
    return a[0];
}
static int64_t host_d3_norm_sqr(int64_t *a) {
    const host_cd3 *v = (const host_cd3 *)(uintptr_t)a[0];
    return (int64_t)host_f64_to_bits(v->x * v->x + v->y * v->y + v->z * v->z);
}
static int64_t host_d3_norm(int64_t *a) {
    return (int64_t)host_f64_to_bits(host_sqrt_value(
        host_f64_from_bits((uint64_t)host_d3_norm_sqr(a))));
}
static int64_t host_d3_sub(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *left = (const host_cd3 *)(uintptr_t)a[1];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[2];
    double x = left->x - right->x, y = left->y - right->y,
           z = left->z - right->z;
    out->x = x; out->y = y; out->z = z;
    return a[0];
}
static int64_t host_d3_sub_equ(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    const host_cd3 *right = (const host_cd3 *)(uintptr_t)a[1];
    out->x -= right->x; out->y -= right->y; out->z -= right->z;
    return a[0];
}
static int64_t host_d3_unit(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    double norm = host_sqrt_value(out->x * out->x + out->y * out->y + out->z * out->z);
    if (norm != 0) { out->x /= norm; out->y /= norm; out->z /= norm; }
    return a[0];
}
static int64_t host_d3_zero(int64_t *a) {
    host_cd3 *out = (host_cd3 *)(uintptr_t)a[0];
    out->x = out->y = out->z = 0;
    return a[0];
}
static int64_t host_low_pass1(int64_t *a) {
    double alpha = host_f64_from_bits((uint64_t)a[0]);
    double y0 = host_f64_from_bits((uint64_t)a[1]);
    double y = host_f64_from_bits((uint64_t)a[2]);
    double dt = host_f64_from_bits((uint64_t)a[3]);
    double decay = host_f64_from_bits(
        hc_builtin_exp((uint64_t)(int64_t)(-alpha * dt)));
    double result = y0 * decay + y * (1.0 - decay);
    uint64_t bits;
    memcpy(&bits, &result, sizeof(bits));
    return (int64_t)bits;
}
static int64_t host_clamp_f64(int64_t *a) {
    double value = host_f64_from_bits((uint64_t)a[0]);
    double lo = host_f64_from_bits((uint64_t)a[1]);
    double hi = host_f64_from_bits((uint64_t)a[2]);
    uint64_t bits;
    value = value < lo ? lo : value > hi ? hi : value;
    memcpy(&bits, &value, sizeof(bits));
    return (int64_t)bits;
}
static int64_t host_max_f64(int64_t *a) {
    double left = host_f64_from_bits((uint64_t)a[0]);
    double right = host_f64_from_bits((uint64_t)a[1]);
    uint64_t bits;
    double result = left > right ? left : right;
    memcpy(&bits, &result, sizeof(bits));
    return (int64_t)bits;
}
static int64_t host_calloc(int64_t *a) {
    void *p = arena_alloc(a[0], guest_allocation_owner(a[1]),
                          (uintptr_t)__builtin_return_address(0));
    memset(p, 0, (size_t)a[0]);
    return (int64_t)(uintptr_t)p;
}
static struct aligned_guest_allocation *host_find_aligned_allocation(void *p) {
    for (size_t i = 0; i < sizeof(aligned_guest_allocations) /
                            sizeof(aligned_guest_allocations[0]); i++)
        if (aligned_guest_allocations[i].user == p)
            return &aligned_guest_allocations[i];
    return NULL;
}
static int64_t host_aligned_alloc(int64_t *a, int clear) {
    int64_t count = a[0], alignment = a[1], misalignment = a[3];
    if (count < 0 || alignment <= 0 || (alignment & (alignment - 1)) ||
        misalignment < 0 || (uint64_t)count + (uint64_t)alignment +
            sizeof(void *) + (uint64_t)misalignment > DATA_BYTES)
        zc_fail("aligned allocation arguments are invalid");
    size_t slot;
    for (slot = 0; slot < sizeof(aligned_guest_allocations) /
                        sizeof(aligned_guest_allocations[0]); slot++)
        if (!aligned_guest_allocations[slot].user)
            break;
    if (slot == sizeof(aligned_guest_allocations) /
                 sizeof(aligned_guest_allocations[0]))
        zc_fail("aligned allocation registry exhausted");
    size_t extra = (size_t)alignment - 1 + sizeof(void *) +
                   (size_t)misalignment;
    void *base = arena_alloc(count + (int64_t)extra,
                             guest_allocation_owner(a[2]),
                             (uintptr_t)__builtin_return_address(0));
    uintptr_t user = (uintptr_t)base + sizeof(void *);
    user = (user + (uintptr_t)alignment - 1) & ~((uintptr_t)alignment - 1);
    user += (uintptr_t)misalignment;
    if (clear)
        memset((void *)user, 0, (size_t)count);
    aligned_guest_allocations[slot] = (struct aligned_guest_allocation){
        .user = (void *)user, .base = base, .requested = (size_t)count};
    return (int64_t)user;
}
static int64_t host_malloc_aligned(int64_t *a) {
    return host_aligned_alloc(a, 0);
}
static int64_t host_calloc_aligned(int64_t *a) {
    return host_aligned_alloc(a, 1);
}
static int64_t host_free(int64_t *a) {
    void *p = (void *)(uintptr_t)a[0];
    struct aligned_guest_allocation *aligned = host_find_aligned_allocation(p);
    if (aligned) {
        void *base = aligned->base;
        memset(aligned, 0, sizeof(*aligned));
        __AIWNIOS_Free(base);
    } else {
        free(p);
    }
    return 0;
}
static int64_t host_msize(int64_t *a) {
    struct aligned_guest_allocation *aligned =
        host_find_aligned_allocation((void *)(uintptr_t)a[0]);
    return aligned ? (int64_t)aligned->requested
                   : MSize((void *)(uintptr_t)a[0]);
}
static int64_t host_managed_allocation_size_ptr(uintptr_t value) {
    struct aligned_guest_allocation *aligned =
        host_find_aligned_allocation((void *)value);
    if (aligned)
        return (int64_t)aligned->requested;
    int valid = value >= (uintptr_t)data_arena + sizeof(struct block) &&
                value < (uintptr_t)data_arena + DATA_BYTES;
    valid |= value >= (uintptr_t)code_arena + sizeof(struct block) &&
             value < (uintptr_t)code_arena + CODE_BYTES;
    if (!valid || value % 16)
        return 0;
    struct block *b = (struct block *)value - 1;
    if (b->magic != BLOCK_MAGIC || !b->used)
        return 0;
    return (int64_t)b->requested;
}
static int64_t host_mheap_ctrl(int64_t *a) {
    uintptr_t value = (uintptr_t)a[0];
    struct aligned_guest_allocation *aligned =
        host_find_aligned_allocation((void *)value);
    if (aligned)
        value = (uintptr_t)aligned->base;
    int valid = value >= (uintptr_t)data_arena + sizeof(struct block) &&
                value < (uintptr_t)data_arena + DATA_BYTES;
    valid |= value >= (uintptr_t)code_arena + sizeof(struct block) &&
             value < (uintptr_t)code_arena + CODE_BYTES;
    if (!valid || value % 16)
        return 0;
    struct block *b = (struct block *)value - 1;
    return b->magic == BLOCK_MAGIC && b->used
        ? (int64_t)(uintptr_t)b->owner : 0;
}
/* Return the requested extent only when p is the start of one of our live
 * managed allocations. Unlike MSize this is safe for stack/static pointers
 * and arbitrary addresses; zero means the allocation extent is unknown. */
static int64_t host_managed_allocation_size(int64_t *a) {
    return host_managed_allocation_size_ptr((uintptr_t)a[0]);
}
static CHashTable *host_valid_task_hash_table(CTask *context) {
    int known = context == &task;
    for (unsigned i = 0; !known && i < GUEST_TASKS; i++)
        known = context == &guest_fibers[i].compiler_task;
    if (!known || !context->hash_table)
        return NULL;
    CHashTable *table = context->hash_table;
    int64_t table_bytes =
        host_managed_allocation_size_ptr((uintptr_t)table);
    if (table_bytes < 0 || (uint64_t)table_bytes < sizeof(*table) ||
        table->mask < 0 || table->mask >= (1 << 20) || !table->body)
        return NULL;
    uint64_t body_bytes = ((uint64_t)table->mask + 1) * sizeof(*table->body);
    if (host_managed_allocation_size_ptr((uintptr_t)table->body) <
        (int64_t)body_bytes)
        return NULL;
    return table;
}
static CHashTable *host_active_task_hash_table(void) {
    CHashTable *table = host_valid_task_hash_table(Fs);
    /* Window-manager and input globals are inherited from the root module
     * context. A transient child context with a stale table must not make a
     * shared GUI callback dereference an arbitrary body pointer. */
    if (!table && Fs != &task)
        table = host_valid_task_hash_table(&task);
    return table;
}
static int64_t host_check_ptr(int64_t *a) {
    uintptr_t value = (uintptr_t)a[0];
    /* ZealOS CheckPtr tests whether an address is mapped, not whether it is
     * the start of a live allocation. The guest arenas and compiler task
     * records are mapped; Fs points at one of those host-side CTask records. */
    if ((value >= (uintptr_t)data_arena &&
         value < (uintptr_t)data_arena + DATA_BYTES) ||
        (value >= (uintptr_t)code_arena &&
         value < (uintptr_t)code_arena + CODE_BYTES) ||
        (value >= (uintptr_t)&task &&
         value < (uintptr_t)&task + sizeof(task)))
        return 1;
    for (unsigned i = 0; i < GUEST_TASKS; i++)
        if ((value >= (uintptr_t)guest_fibers[i].words &&
             value < (uintptr_t)guest_fibers[i].words +
                     sizeof(guest_fibers[i].words)) ||
            (value >= (uintptr_t)guest_fibers[i].stack &&
             value < (uintptr_t)guest_fibers[i].stack +
                     sizeof(guest_fibers[i].stack)) ||
            (value >= (uintptr_t)&guest_fibers[i].compiler_task &&
             value < (uintptr_t)&guest_fibers[i].compiler_task +
                     sizeof(guest_fibers[i].compiler_task)))
            return 1;
    if (!value)
        return 0;
    /* The root shell runs on the boot stack, outside the managed arenas and
     * fiber stacks above. Ask the EL1 translation regime instead of guessing
     * a stack range. AT reports a translation fault in PAR_EL1 without
     * dereferencing the address. Preserve DAIF while PAR_EL1 is in use. */
    uint64_t saved_daif, par;
    __asm__ volatile("mrs %0, daif\n"
                     "msr daifset, #2\n"
                     "at s1e1r, %2\n"
                     "isb\n"
                     "mrs %1, par_el1\n"
                     "msr daif, %0\n"
                     "isb\n"
                     : "=&r"(saved_daif), "=&r"(par)
                     : "r"(value) : "memory");
    return !(par & 1);
}
static int64_t host_copy(int64_t *a) {
    return (int64_t)(uintptr_t)memcpy((void *)(uintptr_t)a[0], (void *)(uintptr_t)a[1],
                                      (size_t)a[2]);
}
/* ARM64 replacement for GrAsm.ZC's _DC_BLOT_COLOR4. Each U64 in the source
 * holds eight packed 4-bit pixels. The destination stores one byte per eight
 * pixels in each of four color bitplanes; the cache avoids rewriting unchanged
 * groups. */
static int64_t host_dc_blot_color4(int64_t *a) {
    uint8_t *dst = (uint8_t *)(uintptr_t)a[0];
    uint64_t *img = (uint64_t *)(uintptr_t)a[1];
    uint64_t *cache = (uint64_t *)(uintptr_t)a[2];
    if (a[3] < 0 || (uint64_t)a[3] > SIZE_MAX / 4 ||
        (a[3] && (!dst || !img || !cache)))
        return -1;
    size_t count = (size_t)a[3];
    for (size_t i = 0; i < count; i++) {
        uint64_t pixels = img[i];
        if (pixels == cache[i])
            continue;
        cache[i] = pixels;
        for (unsigned plane = 0; plane < 4; plane++) {
            uint8_t packed = 0;
            for (unsigned pixel = 0; pixel < 8; pixel++)
                packed |= (uint8_t)(((pixels >> (pixel * 8 + plane)) & 1) << pixel);
            dst[(size_t)plane * count + i] = packed;
        }
    }
    return 0;
}
/* ARM64 replacement for GrAsm.ZC's x86 GrRopEquU8NoClipping. The original
 * lookup tables expand one glyph bit into an eight-pixel mask and one text
 * attribute into eight copies of a palette index. This scalar version keeps
 * the same row-stride/transparent-foreground behavior without x86 assembly. */
static int64_t gr_rop_equ_u8_no_clipping(uint64_t packed, uint8_t *dst,
                                         int64_t stride,
                                         const uint64_t *font) {
    if (!dst || stride <= 0 || stride > (1 << 24))
        return -1;

    unsigned ch = (unsigned)(packed & 0xffu);
    uint8_t fg = (uint8_t)guest_gr_colors[(packed >> 8) & 0xffu];
    if (!font)
        font = guest_gr_font;
    const uint8_t *rows = (const uint8_t *)&font[ch];
    int underline = (packed & 0x80000000u) != 0;
    for (unsigned y = 0; y < 8; y++) {
        uint8_t bits = rows[y];
        if (underline && y == 7)
            bits = 0xff;
        if (!bits)
            continue;
        for (unsigned x = 0; x < 8; x++)
            if (bits & (1u << x))
                dst[(size_t)y * (size_t)stride + x] = fg;
    }
    return 0;
}
static int64_t host_gr_rop_equ_u8_no_clipping(int64_t *a) {
    return gr_rop_equ_u8_no_clipping((uint64_t)a[0],
        (uint8_t *)(uintptr_t)a[1], a[2], guest_gr_font);
}
static int64_t host_gr_rop_equ_u8_with_font(int64_t *a) {
    int64_t result = gr_rop_equ_u8_no_clipping((uint64_t)a[1],
        (uint8_t *)(uintptr_t)a[2], a[3],
        (const uint64_t *)(uintptr_t)a[0]);
    return result < 0 ? result : 42;
}

static void init_guest_gr_tables(void) {
    if (guest_gr_tables_ready)
        return;
    /* Both font tables are pinned to the same ZealOS revision as the source
     * modules. They store each 8x8 glyph row-major, with bit 0 at the left
     * edge, exactly as RawPutChar and GrRopEquU8NoClipping consume them. */
    memcpy(guest_gr_font, zeal_font_std, sizeof(guest_gr_font));
    memcpy(guest_gr_aux_font, zeal_font_aux, sizeof(guest_gr_aux_font));
    /* GrUpdateTextFG masks the attribute to the low foreground nibble before
     * calling GrRopEquU8NoClipping. The renderer's
     * intermediate surface is palette-indexed; foreground-only stores use
     * that four-bit color until GrInit/display palette setup is ported. */
    for (unsigned attr = 0; attr < 256; attr++)
        guest_gr_colors[attr] = attr & 0x0f;
    guest_gr_tables_ready = 1;
}
static int64_t host_compare(int64_t *a) {
    if (a[2] < 0)
        return 0;
    return memcmp((const void *)(uintptr_t)a[0],
                  (const void *)(uintptr_t)a[1], (size_t)a[2]);
}
static int64_t host_str_copy(int64_t *a) {
    unsigned char *dst = (unsigned char *)(uintptr_t)a[0];
    const unsigned char *src = (const unsigned char *)(uintptr_t)a[1];
    if (!dst)
        return 0;
    if (!src) {
        *dst = 0;
        return 0;
    }
    do {
        *dst++ = *src;
    } while (*src++);
    return 0;
}
static unsigned char host_ascii_upper(unsigned char c) {
    return c >= 'a' && c <= 'z' ? (unsigned char)(c - ('a' - 'A')) : c;
}
static int64_t host_str_nicompare(int64_t *a) {
    const unsigned char *s1 = (const unsigned char *)(uintptr_t)a[0];
    const unsigned char *s2 = (const unsigned char *)(uintptr_t)a[1];
    int64_t n = a[2];
    if (!s1) s1 = (const unsigned char *)"";
    if (!s2) s2 = (const unsigned char *)"";
    if (n < 0) return 0;
    for (int64_t i = 0; i < n; i++) {
        unsigned char c1 = host_ascii_upper(s1[i]);
        unsigned char c2 = host_ascii_upper(s2[i]);
        if (c1 != c2 || !c1)
            return (int64_t)c1 - (int64_t)c2;
    }
    return 0;
}
/* TaskBridge's current ARM64 Caller fallback has no native ZealOS call-stack
 * metadata and returns NULL. The direct KMain prerequisite probe uses the
 * same documented value so KDefine can publish define-list metadata without
 * inventing an address. */
static int64_t host_stock_probe_caller(int64_t *a) {
    (void)a;
    return 0;
}
/* The pinned x86 Kernel/StrA.ZC contains an unconditional x86 asm block,
 * which cannot be compiled by the ARM64 direct-startup probe. Its portable
 * StrOcc routine is needed by KDate; provide that exact stock behavior as a
 * probe prerequisite while leaving the pinned source untouched. */
static int64_t host_stock_probe_str_occ(int64_t *a) {
    const unsigned char *src = (const unsigned char *)(uintptr_t)a[0];
    unsigned char ch = (unsigned char)a[1];
    int64_t count = 0;
    if (!src)
        return 0;
    while (*src)
        if (*src++ == ch)
            count++;
    return count;
}
static int64_t host_stock_probe_unsupported_hash_rem_del(int64_t *a) {
    (void)a;
    zc_fail("stock StartOS probe reached unimplemented HashRemDel");
    return 0;
}
static int64_t host_stock_probe_lxchg_i64(int64_t *a) {
    int64_t *address = (int64_t *)(uintptr_t)a[0];
    if (!address)
        return 0;
    return __atomic_exchange_n(address, a[1], __ATOMIC_SEQ_CST);
}
static int64_t host_str_icompare(int64_t *a) {
    const unsigned char *s1 = (const unsigned char *)(uintptr_t)a[0];
    const unsigned char *s2 = (const unsigned char *)(uintptr_t)a[1];
    if (!s1) s1 = (const unsigned char *)"";
    if (!s2) s2 = (const unsigned char *)"";
    for (;;) {
        unsigned char c1 = host_ascii_upper(*s1++);
        unsigned char c2 = host_ascii_upper(*s2++);
        if (c1 != c2 || !c1)
            return (int64_t)c1 - (int64_t)c2;
    }
}
static int64_t host_str_imatch(int64_t *a) {
    const unsigned char *needle = (const unsigned char *)(uintptr_t)a[0];
    const unsigned char *haystack = (const unsigned char *)(uintptr_t)a[1];
    const unsigned char *start, *n, *h;
    if (!needle || !haystack) return 0;
    for (start = haystack; ; start++) {
        n = needle;
        h = start;
        while (*n && *h && host_ascii_upper(*n) == host_ascii_upper(*h)) {
            n++;
            h++;
        }
        if (!*n) return (int64_t)(uintptr_t)start;
        if (!*start) return 0;
    }
}
static int64_t host_str_match(int64_t *a) {
    const char *needle = (const char *)(uintptr_t)a[0];
    const char *haystack = (const char *)(uintptr_t)a[1];
    if (!needle || !haystack)
        return 0;
    return (int64_t)(uintptr_t)strstr(haystack, needle);
}
static int64_t host_str_compare(int64_t *a) {
    const unsigned char *s1 = (const unsigned char *)(uintptr_t)a[0];
    const unsigned char *s2 = (const unsigned char *)(uintptr_t)a[1];
    if (!s1) s1 = (const unsigned char *)"";
    if (!s2) s2 = (const unsigned char *)"";
    while (*s1 && *s1 == *s2) {
        s1++;
        s2++;
    }
    return (int64_t)*s1 - (int64_t)*s2;
}
static int64_t host_str_ncompare(int64_t *a) {
    const unsigned char *s1 = (const unsigned char *)(uintptr_t)a[0];
    const unsigned char *s2 = (const unsigned char *)(uintptr_t)a[1];
    int64_t n = a[2];
    int64_t i = 0;
    if (!s1) s1 = (const unsigned char *)"";
    if (!s2) s2 = (const unsigned char *)"";
    while (i < n && s1[i] && s1[i] == s2[i])
        i++;
    if (i == n)
        return 0;
    return (int64_t)s1[i] - (int64_t)s2[i];
}
static int64_t host_lex_define_text(int64_t *a) {
    const char *name = (const char *)(uintptr_t)a[0];
    CHashDefineStr *define = name ? (CHashDefineStr *)HashFind(
        (char *)name, Fs->hash_table, HTT_DEFINE_STR, 1) : NULL;
    /* Borrow the compiler-owned text; source hash layouts/types differ. */
    return define ? (int64_t)(uintptr_t)define->data : 0;
}
static int64_t host_task_lex_define_text(int64_t *a) {
    const char *name = (const char *)(uintptr_t)a[0];
    void *guest_task = (void *)(uintptr_t)a[1];
    if (!name || !guest_task)
        return 0;
    for (unsigned i = 0; i < GUEST_TASKS; i++) {
        if (guest_fibers[i].words != guest_task ||
            guest_fibers[i].state != GUEST_RUNNABLE)
            continue;
        CTask *compiler = i ? &guest_fibers[i].compiler_task : &task;
        CHashTable *table = host_valid_task_hash_table(compiler);
        CHashDefineStr *define = table ? (CHashDefineStr *)HashFind(
            (char *)name, table, HTT_DEFINE_STR, 1) : NULL;
        return define ? (int64_t)(uintptr_t)define->data : 0;
    }
    return 0;
}
static int64_t host_define_mirror(int64_t *a) {
    const char *name = (const char *)(uintptr_t)a[0];
    const char *value = (const char *)(uintptr_t)a[1];
    CHashDefineStr *define;
    if (!name || !value)
        return 0;
    define = (CHashDefineStr *)HashFind((char *)name, Fs->hash_table,
                                         HTT_DEFINE_STR, 1);
    if (define) {
        A_FREE(define->data);
        define->data = A_STRDUP((char *)value, NULL);
    } else {
        define = A_CALLOC(sizeof(*define), NULL);
        define->base.str = A_STRDUP((char *)name, NULL);
        define->base.type = HTT_DEFINE_STR;
        define->data = A_STRDUP((char *)value, NULL);
        HashAdd(&define->base, Fs->hash_table);
    }
    return 0;
}
static int64_t host_set(int64_t *a) {
    return (int64_t)(uintptr_t)memset((void *)(uintptr_t)a[0], (int)a[1], (size_t)a[2]);
}
static int64_t host_memset_u32(int64_t *a) {
    uint32_t *dst = (uint32_t *)(uintptr_t)a[0];
    uint32_t value = (uint32_t)a[1];
    int64_t count = a[2];
    if (count < 0 || (uint64_t)count > SIZE_MAX / sizeof(*dst))
        return 0;
    for (int64_t i = 0; i < count; i++)
        dst[i] = value;
    return (int64_t)(uintptr_t)dst;
}
static int64_t host_memset_u16(int64_t *a) {
    uint16_t *dst = (uint16_t *)(uintptr_t)a[0];
    uint16_t value = (uint16_t)a[1];
    int64_t count = a[2];
    if (!dst || count < 0 || (uint64_t)count > SIZE_MAX / sizeof(*dst))
        return 0;
    for (int64_t i = 0; i < count; i++)
        dst[i] = value;
    return (int64_t)(uintptr_t)dst;
}
static int64_t host_memset_i64(int64_t *a) {
    int64_t *dst = (int64_t *)(uintptr_t)a[0];
    int64_t count = a[2];
    if (!dst || count < 0 || (uint64_t)count > SIZE_MAX / sizeof(*dst))
        return 0;
    for (int64_t i = 0; i < count; i++)
        dst[i] = a[1];
    return (int64_t)(uintptr_t)dst;
}
static int64_t host_puts(int64_t *a) {
    const char *text = (const char *)(uintptr_t)a[0];
    zc_output((void *)text);
    guest_task_text_output(text);
    return 0;
}
static void guest_task_text_output(const char *text) {
    if (!guest_task_bound || !text || guest_current >= GUEST_TASKS ||
        guest_fibers[guest_current].state != GUEST_RUNNABLE)
        return;
    struct guest_fiber *f = &guest_fibers[guest_current];
    /* Parser diagnostics are replayed only after the checkpoint commits or
     * rolls back. Doc mutations must never be undone by compiler recovery. */
    if (f->user_diagnostic_active) return;
    /* Both the pinned InputFilterTask (a normal Spawn) and the native filter
     * publish TASKf_INPUT_FILTER_TASK. Their formatted output is StdIn for
     * the linked recipient, through the original KeyDev message producer. */
    if (*guest_flags(f) & GUEST_INPUT_FILTER_TASK) {
        CHashFun *put = (CHashFun *)HashFind(
            "KDInputFilterPutS", Fs->hash_table, HTT_FUN, 1);
        if (put && put->fun_ptr && put->argc == 1 &&
            !(put->base.base.type & HTF_EXTERN)) {
            FFI_CALL_TOS_1(put->fun_ptr, (int64_t)(uintptr_t)text);
            return;
        }
    }
    if (f->user_output_writer && !f->user_output_suppressed) {
        FFI_CALL_TOS_2(f->user_output_writer, (int64_t)(uintptr_t)text,
                       (int64_t)(uintptr_t)f->words);
        return;
    }
    unsigned char *task = (unsigned char *)guest_fibers[guest_current].words;
    int64_t left = *(int64_t *)(task + guest_win_left_off);
    int64_t right = *(int64_t *)(task + guest_win_right_off);
    int64_t top = *(int64_t *)(task + guest_win_top_off);
    int64_t bottom = *(int64_t *)(task + guest_win_bottom_off);
    uint32_t attr = *(uint8_t *)(task + guest_text_attr_off);
    (void)zeal_fb_task_text_write(guest_current, left, right, top, bottom,
                                  attr, text);
}
static int64_t host_swap(int64_t *a) {
    int64_t *x = (void *)(uintptr_t)a[0], *y = (void *)(uintptr_t)a[1], v = *x;
    *x = *y;
    *y = v;
    return v;
}
/* GenFFIBinding passes X0 = argv[]; raw CHash* APIs must not be bound directly. */
static int64_t host_hash_table_new(int64_t *a) {
    void *owner = a[1] ? guest_allocation_owner(a[1]) : NULL;
    return (int64_t)(uintptr_t)HashTableNew(a[0], owner);
}
static int64_t host_hash_table_del(int64_t *a) {
    if (a[0])
        HashTableDel((CHashTable *)(uintptr_t)a[0]);
    return 0;
}
/* Stock KHashB's HashTablePurge removes older exported compiler bindings
 * after a same-name function/global has taken ownership. Its source wrapper
 * also emits x86 PUSHFD/CLI/POPFD, so provide the same table operation at the
 * ARM64 bridge boundary. The current ARM64 task model is cooperative and
 * single-core; there is no preemption window around this short mutation. */
static int64_t host_hash_table_purge(int64_t *a) {
    CHashTable *table = (CHashTable *)(uintptr_t)a[0];
    int64_t table_bytes, body_bytes, removed = 0;
    if (!table)
        return 0;
    table_bytes = host_managed_allocation_size_ptr((uintptr_t)table);
    if (table_bytes < (int64_t)sizeof(*table) || table->mask < 0 ||
        table->mask >= (1 << 20) || !table->body)
        zc_fail("HashTablePurge received an invalid table");
    body_bytes = host_managed_allocation_size_ptr((uintptr_t)table->body);
    if (body_bytes < 0 ||
        (uint64_t)body_bytes < ((uint64_t)table->mask + 1) * sizeof(*table->body))
        zc_fail("HashTablePurge received an invalid bucket array");
    for (int64_t bucket = 0; bucket <= table->mask; bucket++) {
        for (CHash *entry = table->body[bucket]; entry; entry = entry->next) {
            if (!(entry->type & (UINT32_C(0x40) | UINT32_C(0x08))))
                continue;
            for (CHash *older = entry->next; older; older = older->next) {
                /* Pinned ZealOS KernelA.HH values: HTT_EXPORT_SYS_SYM=1,
                 * HTT_GLOBAL_VAR=8, and HTT_FUN=0x40. */
                if ((older->type & UINT32_C(0x01)) && older->str && entry->str &&
                    !strcmp(older->str, entry->str)) {
                    if (HashRemDel(older, table, 1))
                        removed++;
                    break;
                }
            }
        }
    }
    return removed;
}
/* Stock System/Hash uses the compiler's HashEntrySize helper to show the
 * logical storage size of symbols. The ARM64 compiler uses the AIWNIOS hash
 * records, so calculate the equivalent size from those records rather than
 * exposing the self-hosted x86 compiler's private layout. Unsupported entry
 * kinds retain stock's -1 sentinel. */
static int host_compiler_hash_contains(CHash *needle) {
    CHashTable *table = host_active_task_hash_table();
    uint64_t walked = 0;
    for (unsigned depth = 0; table && depth < 64; depth++) {
        int64_t bytes = host_managed_allocation_size_ptr((uintptr_t)table);
        if (bytes < (int64_t)sizeof(*table) || table->mask < 0 ||
            table->mask >= (1 << 20) || !table->body ||
            host_managed_allocation_size_ptr((uintptr_t)table->body) <
                (int64_t)(((uint64_t)table->mask + 1) * sizeof(*table->body)))
            return 0;
        for (int64_t i = 0; i <= table->mask; i++) {
            CHash *entry = table->body[i];
            while (entry && walked < (1u << 20)) {
                if (entry == needle)
                    return 1;
                entry = entry->next;
                walked++;
            }
            if (entry)
                return 0;
        }
        table = table->next;
    }
    return 0;
}

static int64_t host_guest_define_size(CHash *entry) {
    /* ZealOS guest CHashDefineStr uses stock HTT_DEFINE_STR=0x4 and stores
     * its data member after CHashSrcSym. AIWNIOS CHashDefineStr uses type 1
     * and a shorter record. Resolve the pinned guest member offset instead
     * of interpreting one layout as the other. */
    const int64_t guest_define_type = 0x00004;
    CHashTable *compiler = host_active_task_hash_table();
    CHashClass *cls;
    CMemberLst *member;
    int64_t bytes;
    char *data;
    if (!entry || !(entry->type & guest_define_type) || !compiler)
        return -1;
    cls = (CHashClass *)HashFind("CHashDefineStr", compiler, HTT_CLASS, 1);
    member = cls ? MemberFind("data", cls) : NULL;
    if (!member || member->off < 0 ||
        (uint64_t)member->off > SIZE_MAX - sizeof(data))
        return -1;
    bytes = host_managed_allocation_size_ptr((uintptr_t)entry);
    if (bytes < member->off + (int64_t)sizeof(data))
        return -1;
    data = *(char **)((unsigned char *)entry + member->off);
    return data ? host_managed_allocation_size_ptr((uintptr_t)data) : 0;
}

static int64_t host_hash_entry_size(int64_t *a) {
    CHash *entry = (CHash *)(uintptr_t)a[0];
    if (!entry)
        return -1;
    if (!host_compiler_hash_contains(entry)) {
        int64_t guest_size = host_guest_define_size(entry);
        if (guest_size >= 0)
            return guest_size;
        return -1;
    }
    if (entry->type & HTT_DEFINE_STR) {
        CHashDefineStr *define = (CHashDefineStr *)entry;
        return define->data ? MSize(define->data) : 0;
    }
    if (entry->type & HTT_GLBL_VAR) {
        CHashGlblVar *global = (CHashGlblVar *)entry;
        return global->var_class ? global->var_class->sz : -1;
    }
    if (entry->type & HTT_CLASS)
        return ((CHashClass *)entry)->sz;
    if (entry->type & HTT_KEYWORD)
        return entry->str ? (int64_t)strlen(entry->str) : 0;
    if (entry->type & HTT_FUN)
        return -1;
    return -1;
}
static int64_t host_pci_read_u32(int64_t *a) {
    return zc_pci_config_read32((uint32_t)a[0], (uint32_t)a[1],
                                (uint32_t)a[2], (uint32_t)a[3]);
}
static int64_t host_pci_read_u16(int64_t *a) {
    uint32_t reg = (uint32_t)a[3];
    uint32_t value = zc_pci_config_read32((uint32_t)a[0], (uint32_t)a[1],
                                          (uint32_t)a[2], reg);
    return (value >> ((reg & 3u) * 8u)) & 0xffffu;
}
static int64_t host_pci_read_u8(int64_t *a) {
    uint32_t reg = (uint32_t)a[3];
    uint32_t value = zc_pci_config_read32((uint32_t)a[0], (uint32_t)a[1],
                                          (uint32_t)a[2], reg);
    return (value >> ((reg & 3u) * 8u)) & 0xffu;
}
/* ZealOS and Aiwnios use different CHash type bits. Guest code that searches
 * the active compiler table supplies ZealOS HTT_* masks, while entries in
 * that table were created by the Aiwnios parser. Keep task-private and
 * application-owned hash tables in their native guest namespace. */
static int64_t host_compiler_hash_mask(int64_t mask) {
    if (mask == -1)
        return mask;
    uint64_t guest = (uint64_t)mask;
    uint64_t types = guest & 0x1ffffu; /* ZealOS HTG_TYPE_MASK */
    uint64_t mapped = guest & ~0x1ffffULL;
    if (types & 0x00004u) mapped |= 0x00001u; /* DEFINE_STR */
    if (types & 0x00200u) mapped |= 0x00002u; /* KEYWORD */
    if (types & 0x00010u) mapped |= 0x00004u; /* CLASS */
    if (types & 0x00008u) mapped |= 0x00008u; /* GLOBAL_VAR */
    if (types & 0x00040u) mapped |= 0x00010u; /* FUN */
    if (types & 0x00001u) mapped |= 0x00100u; /* EXPORT_SYS_SYM */
    if (types & 0x00002u) mapped |= 0x00080u; /* IMPORT_SYS_SYM */
    if (types & 0x00020u) mapped |= 0x00004u; /* INTERNAL_TYPE class */
    /* Preserve task/application-specific kinds such as FRAME_PTR and the
     * custom autocomplete and DolDoc hash types. */
    mapped |= types & ~0x0027fu;
    return (int64_t)mapped;
}
static int64_t host_guest_hash_result(CHash *found) {
    if (found)
        found->use_cnt = (int32_t)((uint32_t)found->use_cnt + 1u);
    return (int64_t)(uintptr_t)found;
}
/* Search only the guest-format table. Callers that inspect guest-only fields
 * must not receive the fallback compiler-format object from host_hash_find. */
static int64_t host_hash_find_local(int64_t *a) {
    CHashTable *table = (CHashTable *)(uintptr_t)a[1];
    if (!a[0] || a[3] != 1)
        return 0;
    for (unsigned depth = 0; table && depth < 64; depth++) {
        /* A linked compiler table uses different entry layouts and type bits. */
        if (table == task.hash_table)
            return 0;
        for (unsigned i = 0; i < GUEST_TASKS; i++)
            if (guest_fibers[i].state == GUEST_RUNNABLE &&
                table == guest_fibers[i].compiler_task.hash_table)
                return 0;
        int64_t bytes = host_managed_allocation_size_ptr((uintptr_t)table);
        if (bytes < (int64_t)sizeof(*table) || table->mask < 0 ||
            table->mask >= (1 << 20) || !table->body ||
            host_managed_allocation_size_ptr((uintptr_t)table->body) <
                (int64_t)(((uint64_t)table->mask + 1) * sizeof(*table->body)))
            return 0;
        CHash *found = HashSingleTableFind((char *)(uintptr_t)a[0], table,
                                           a[2], 1);
        if (found)
            return host_guest_hash_result(found);
        table = table->next;
    }
    return 0;
}
static int64_t host_hash_find(int64_t *a) {
    CHashTable *table = (CHashTable *)(uintptr_t)a[1];
    int64_t mask = a[2];
    char *name = (char *)(uintptr_t)a[0];
    /* Only pass a table to native HashFind after validating its complete
     * managed allocation, including the body extent implied by its mask. */
    int64_t table_bytes = host_managed_allocation_size_ptr((uintptr_t)table);
    if (table_bytes >= (int64_t)sizeof(*table) && table->mask >= 0 &&
        table->mask < (1 << 20) && table->body &&
        host_managed_allocation_size_ptr((uintptr_t)table->body) >=
            (int64_t)(((uint64_t)table->mask + 1) * sizeof(*table->body))) {
        CHash *found = HashFind(name, table, mask, a[3]);
        if (found)
            return host_guest_hash_result(found);
        /* A guest task's private ZealOS definitions and its compiler names
         * live in separate chains. Search the latter only after the task's
         * own chain, and only for compiler symbol types; arbitrary application
         * hash tables must retain their own namespace. */
        if (!guest_task_bound || guest_current >= GUEST_TASKS || a[3] < 1 ||
            table != *(CHashTable **)((unsigned char *)
                     guest_fibers[guest_current].words + guest_hash_table_off) ||
            (mask != -1 && !(mask & 0x0027f)))
            return 0;
        CHashTable *compiler = host_active_task_hash_table();
        if (!compiler)
            return 0;
        int64_t remaining = a[3];
        for (int64_t n = 1; n < a[3] && HashFind(name, table, mask, n); n++)
            remaining--;
        return host_guest_hash_result(HashFind(name, compiler,
                                              host_compiler_hash_mask(mask),
                                              remaining));
    }

    /* Some guest CTask mirrors carry addresses outside the managed host
     * arena. Resolve those through the active compiler task's validated
     * table, which is where DefineLoad mirrors task-local string defines. */
    CHashTable *compiler_table = host_active_task_hash_table();
    if (!compiler_table && guest_task_bound && guest_current < GUEST_TASKS &&
        guest_fibers[guest_current].state == GUEST_RUNNABLE)
        compiler_table = guest_current
            ? guest_fibers[guest_current].compiler_task.hash_table
            : task.hash_table;
    if (compiler_table) {
        if (mask == -1 || (mask & 0x0027f))
            return host_guest_hash_result(HashFind(
                name, compiler_table, host_compiler_hash_mask(mask), a[3]));
        return 0;
    }
    return 0;
}
/* Native HashFind calls can bypass the FFI adapter when a stock source extern
 * was resolved before TaskBridge. The ARM64 hash implementation calls this
 * only when its table/body is a guest address; redirect to the validated
 * active task compiler table and translate ZealOS type bits. */
CHash *ZcHashFindFallback(char *name, CHashTable *table, int64_t mask,
                          int64_t instance) {
    (void)table;
    CHashTable *compiler_table = host_active_task_hash_table();
    if (!compiler_table || (mask != -1 && !(mask & 0x0027f)))
        return NULL;
    return HashFind(name, compiler_table, host_compiler_hash_mask(mask),
                    instance);
}
/* Kernel/KHashA.ZC SYS_HASH_STR: 64-bit rotate-through-carry addition,
 * then fold the upper bits with the carry from the 16-bit shift. */
static uint64_t guest_hash_str(const unsigned char *needle) {
    return (uint64_t)HashStr((char *)needle);
}
static int64_t host_guest_hash_str(int64_t *a) {
    return (int64_t)guest_hash_str((const unsigned char *)(uintptr_t)a[0]);
}
static int64_t host_hash_single_table_find(int64_t *a) {
    const unsigned char *needle = (const unsigned char *)(uintptr_t)a[0];
    CHashTable *table = (CHashTable *)(uintptr_t)a[1];
    int64_t mask = a[2], instance = a[3];
    CHash **bucket;
    CHash *entry;

    if (!needle || !table || !table->body || instance <= 0)
        return 0;
    bucket = &table->body[guest_hash_str(needle) & table->mask];
    for (entry = *bucket; entry; entry = entry->next) {
        if ((entry->type & mask) && !strcmp(entry->str, (const char *)(uintptr_t)a[0])) {
            if (!--instance) {
                return host_guest_hash_result(entry);
            }
        }
    }
    return 0;
}
static int64_t host_hash_add(int64_t *a) {
    CHash *entry = (CHash *)(uintptr_t)a[0];
    CHashTable *table = (CHashTable *)(uintptr_t)a[1];
    HashAdd(entry, table);
    /* Stock KDefine inserts task defines with ZealOS type bit 0x4. The
     * embedded Aiwnios compiler scans this shared table using its own
     * HTT_DEFINE_STR bit 0x1, so publish a compiler-format mirror when the
     * stock definition enters the active task table. This is the same
     * projection used by TaskBridge's DefineLoad/ZcDefineMirror path. */
    if (entry && table && guest_task_bound && guest_current < GUEST_TASKS &&
        Fs && (entry->type & 0x00004u)) {
        CHashTable *compiler_table = host_active_task_hash_table();
        CHashClass *cls = compiler_table ? (CHashClass *)HashFind(
            "CHashDefineStr", compiler_table, HTT_CLASS, 1) : NULL;
        CMemberLst *data_member = cls ? MemberFind("data", cls) : NULL;
        int64_t bytes = host_managed_allocation_size_ptr((uintptr_t)entry);
        if (data_member && data_member->off >= 0 &&
            bytes >= data_member->off + (int64_t)sizeof(char *)) {
            const char *data = *(char **)((unsigned char *)entry +
                                          data_member->off);
            if (entry->str && data) {
                int64_t args[2] = {(int64_t)(uintptr_t)entry->str,
                                   (int64_t)(uintptr_t)data};
                (void)host_define_mirror(args);
            }
        }
    }
    return 0;
}
/* FramePtr entries own only their name and the generic entry itself. Match
 * the first local entry by name/type and identity, as HashRemDel does; an
 * inherited match must not be removed from its parent's table. */
static int64_t host_frame_ptr_remove(int64_t *a) {
    CHash *wanted = (CHash *)(uintptr_t)a[0];
    CHashTable *table = (CHashTable *)(uintptr_t)a[1];
    int64_t table_bytes = host_managed_allocation_size_ptr((uintptr_t)table);
    if (!wanted || table_bytes < (int64_t)sizeof(*table) || table->mask < 0 ||
        table->mask >= (1 << 20) || !table->body ||
        host_managed_allocation_size_ptr((uintptr_t)table->body) <
            (int64_t)(((uint64_t)table->mask + 1) * sizeof(*table->body)) ||
        host_managed_allocation_size_ptr((uintptr_t)wanted) < (int64_t)sizeof(*wanted) ||
        !(wanted->type & 0x10000) || !wanted->str)
        return 0;
    CHash **link = &table->body[(uint64_t)HashStr(wanted->str) & table->mask];
    uint32_t match_types = (uint32_t)wanted->type & 0x00ffffffu;
    for (CHash *entry = *link; entry; link = &entry->next, entry = *link) {
        if (!((uint32_t)entry->type & match_types) || strcmp(entry->str, wanted->str))
            continue;
        (void)host_guest_hash_result(entry);
        if (entry != wanted)
            return 0;
        *link = entry->next;
        __AIWNIOS_Free(entry->str);
        __AIWNIOS_Free(entry);
        return 1;
    }
    return 0;
}
static int64_t host_hash_add_after(int64_t *a) {
    CHash *entry = (CHash *)(uintptr_t)a[0];
    CHash *predecessor = (CHash *)(uintptr_t)a[1];
    if (!entry || !predecessor)
        return 0;
    entry->next = predecessor->next;
    predecessor->next = entry;
    return 0;
}
static uint32_t *guest_text_plane(int64_t address, int64_t stride,
                                  int64_t rows) {
    uintptr_t p = (uintptr_t)address;
    size_t bytes;
    int in_data, in_code;
    if (!p || p % _Alignof(uint32_t) || stride <= 0 || stride > 512 ||
        rows <= 0 || rows > 512 ||
        (uint64_t)stride * (uint64_t)rows > SIZE_MAX / sizeof(uint32_t))
        return NULL;
    bytes = (size_t)stride * (size_t)rows * sizeof(uint32_t);
    if (p > UINTPTR_MAX - bytes)
        return NULL;
    in_data = p >= (uintptr_t)data_arena &&
              p + bytes <= (uintptr_t)data_arena + sizeof(data_arena);
    in_code = p >= (uintptr_t)code_arena &&
              p + bytes <= (uintptr_t)code_arena + sizeof(code_arena);
    return in_data || in_code ? (uint32_t *)p : NULL;
}
static uint8_t *guest_graphics_surface(void) {
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_graphics_pixels", Fs->hash_table, HTT_GLBL_VAR, 1);
    uintptr_t p;
    size_t bytes = 800u * 600u;
    if (!global || !global->data_addr)
        return NULL;
    p = (uintptr_t)global->data_addr;
    if (p > UINTPTR_MAX - bytes)
        return NULL;
    if ((p >= (uintptr_t)data_arena &&
         p + bytes <= (uintptr_t)data_arena + sizeof(data_arena)) ||
        (p >= (uintptr_t)code_arena &&
         p + bytes <= (uintptr_t)code_arena + sizeof(code_arena)))
        return (uint8_t *)p;
    return NULL;
}
static int guest_source_full_screen_active(void);
static uintptr_t *guest_mesh_owner_surface(void) {
    const size_t bytes = 800u * 600u * sizeof(uintptr_t);
    if (!Fs || !Fs->hash_table) return NULL;
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_mesh_owners", Fs->hash_table, HTT_GLBL_VAR, 1);
    uintptr_t p = global ? (uintptr_t)global->data_addr : 0;
    if (!p || p > UINTPTR_MAX - bytes) return NULL;
    if ((p >= (uintptr_t)data_arena && p + bytes <= (uintptr_t)data_arena + sizeof(data_arena)) ||
        (p >= (uintptr_t)code_arena && p + bytes <= (uintptr_t)code_arena + sizeof(code_arena)))
        return (uintptr_t *)p;
    return NULL;
}
static void guest_mesh_forget_task(void *task) {
    if (!task || !Fs || !Fs->hash_table) return;
    const size_t count = 800u * 600u;
    uintptr_t *owners = guest_mesh_owner_surface();
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_mesh_pixels", Fs->hash_table, HTT_GLBL_VAR, 1);
    uintptr_t p = global ? (uintptr_t)global->data_addr : 0;
    uint8_t *pixels = NULL;
    if (p && p <= UINTPTR_MAX - count &&
        ((p >= (uintptr_t)data_arena && p + count <= (uintptr_t)data_arena + sizeof(data_arena)) ||
         (p >= (uintptr_t)code_arena && p + count <= (uintptr_t)code_arena + sizeof(code_arena))))
        pixels = (uint8_t *)p;
    for (size_t i = 0; i < count; i++) {
        if (guest_mesh_previous_mask[i] && guest_mesh_previous_owner[i] == (uintptr_t)task &&
            !guest_mesh_retired_mask[i]) {
            guest_mesh_retired_mask[i] = 1;
            guest_mesh_retired_pixels++;
            guest_mesh_retired_pending++;
        }
        if (owners && pixels && owners[i] == (uintptr_t)task)
            pixels[i] = 0xff;
    }
}
static uint32_t *guest_graphics_rgba_surface(void) {
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_present_raw", Fs->hash_table, HTT_GLBL_VAR, 1);
    uintptr_t p;
    size_t bytes = 800u * 600u * sizeof(uint32_t);
    if (!global || !global->data_addr)
        return NULL;
    p = (uintptr_t)global->data_addr;
    if (p > UINTPTR_MAX - bytes)
        return NULL;
    if ((p >= (uintptr_t)data_arena &&
         p + bytes <= (uintptr_t)data_arena + sizeof(data_arena)) ||
        (p >= (uintptr_t)code_arena &&
         p + bytes <= (uintptr_t)code_arena + sizeof(code_arena)))
        return (uint32_t *)p;
    return NULL;
}
static uint32_t *guest_graphics_direct_fb_surface(void) {
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_direct_fb_pixels", Fs->hash_table, HTT_GLBL_VAR, 1);
    uintptr_t p;
    size_t bytes = 800u * 600u * sizeof(uint32_t);
    if (!global || !global->data_addr)
        return NULL;
    p = (uintptr_t)global->data_addr;
    if (p > UINTPTR_MAX - bytes)
        return NULL;
    if ((p >= (uintptr_t)data_arena &&
         p + bytes <= (uintptr_t)data_arena + sizeof(data_arena)) ||
        (p >= (uintptr_t)code_arena &&
         p + bytes <= (uintptr_t)code_arena + sizeof(code_arena)))
        return (uint32_t *)p;
    return NULL;
}
static void guest_mesh_overlay_present(void) {
    CHashGlblVar *mesh_global, *palette_global;
    CHashGlblVar *clear_global;
    uint8_t *surface, *mesh;
    uint32_t *rgba, *palette;
    uintptr_t *owners;
    uintptr_t mesh_addr, palette_addr;
    const size_t count = 800u * 600u;
    int mesh_frame_present = 0;
    guest_mesh_overlay_calls++;
    if ((!guest_task_frame_rgba_ready && !guest_source_full_screen_active()) ||
        !Fs || !Fs->hash_table) {
        guest_mesh_overlay_gate_skips++;
        return;
    }
    surface = guest_graphics_surface();
    rgba = guest_graphics_rgba_surface();
    mesh_global = (CHashGlblVar *)HashFind(
        "bootstrap_mesh_pixels", Fs->hash_table, HTT_GLBL_VAR, 1);
    palette_global = (CHashGlblVar *)HashFind(
        "gr_palette", Fs->hash_table, HTT_GLBL_VAR, 1);
    if (!surface || !rgba || !mesh_global || !mesh_global->data_addr ||
        !palette_global || !palette_global->data_addr) {
        guest_mesh_overlay_resource_skips++;
        return;
    }
    mesh_addr = (uintptr_t)mesh_global->data_addr;
    palette_addr = (uintptr_t)palette_global->data_addr;
    if (mesh_addr > UINTPTR_MAX - count ||
        palette_addr > UINTPTR_MAX - 16u * sizeof(uint32_t) ||
        !((mesh_addr >= (uintptr_t)data_arena &&
           mesh_addr + count <= (uintptr_t)data_arena + sizeof(data_arena)) ||
          (mesh_addr >= (uintptr_t)code_arena &&
           mesh_addr + count <= (uintptr_t)code_arena + sizeof(code_arena))) ||
        !((palette_addr >= (uintptr_t)data_arena &&
           palette_addr + 16u * sizeof(uint32_t) <=
               (uintptr_t)data_arena + sizeof(data_arena)) ||
          (palette_addr >= (uintptr_t)code_arena &&
           palette_addr + 16u * sizeof(uint32_t) <=
               (uintptr_t)code_arena + sizeof(code_arena)))) {
        guest_mesh_overlay_range_skips++;
        return;
    }
    mesh = (uint8_t *)mesh_addr;
    owners = guest_mesh_owner_surface();
    palette = (uint32_t *)palette_addr;
    clear_global = (CHashGlblVar *)HashFind(
        "bootstrap_mesh_overlay_clear", Fs->hash_table, HTT_GLBL_VAR, 1);
    int clear_mesh = clear_global && clear_global->data_addr &&
                     *(uint64_t *)clear_global->data_addr;
    guest_mesh_overlay_zero_pixels = 0;
    guest_mesh_overlay_nonzero_pixels = 0;
    // Restore the prior overlay from the freshly composed indexed desktop.
    for (size_t i = 0; i < count; i++) {
        if (guest_mesh_previous_mask[i]) {
            uint8_t base_color = surface[i];
            rgba[i] = palette[base_color < 16 ? base_color : 0];
        }
        if (guest_mesh_retired_mask[i]) {
            guest_mesh_previous_mask[i] = 0;
            guest_mesh_previous_owner[i] = 0;
            guest_mesh_retired_mask[i] = 0;
            guest_mesh_retired_pending--;
        }
    }
    if (clear_mesh) {
        memset(guest_mesh_previous_mask, 0, sizeof(guest_mesh_previous_mask));
        memset(guest_mesh_previous_owner, 0, sizeof(guest_mesh_previous_owner));
        *(uint64_t *)clear_global->data_addr = 0;
    } else {
        // Mesh documents may redraw only when their window is dirty. Keep the
        // last completed mesh layer when this frame contains no new mesh data.
        for (size_t i = 0; i < count; i++) {
            if (mesh[i] != 0xff && mesh[i] < 16) {
                mesh_frame_present = 1;
                break;
            }
        }
        if (mesh_frame_present) {
            memset(guest_mesh_previous_mask, 0,
                   sizeof(guest_mesh_previous_mask));
            for (size_t i = 0; i < count; i++) {
                uint8_t color = mesh[i];
                if (color != 0xff && color < 16)
                    guest_mesh_previous_mask[i] = color + 1;
                guest_mesh_previous_owner[i] = (color != 0xff && color < 16 && owners)
                    ? owners[i] : 0;
            }
        }
    }
    // Store palette index + 1 in the mask so palette entry zero remains
    // drawable, then composite the retained layer above the task windows.
    for (size_t i = 0; i < count; i++) {
        uint8_t encoded = guest_mesh_previous_mask[i];
        if (encoded) {
            uint8_t color = encoded - 1;
            rgba[i] = palette[color];
            guest_mesh_overlay_pixels++;
            if (color)
                guest_mesh_overlay_nonzero_pixels++;
            else
                guest_mesh_overlay_zero_pixels++;
            if (color && guest_mesh_overlay_sample_index == SIZE_MAX) {
                guest_mesh_overlay_sample_index = i;
                guest_mesh_overlay_sample_rgba = rgba[i];
            }
        }
    }
    guest_mesh_overlay_applied_frames++;
}
static int guest_source_full_screen_active(void) {
    if (!Fs || !Fs->hash_table)
        return 0;
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_gr_fullscreen_active", Fs->hash_table, HTT_GLBL_VAR, 1);
    return global && global->data_addr && *(uint64_t *)global->data_addr;
}
static int guest_source_direct_framebuffer_active(void) {
    if (!Fs || !Fs->hash_table)
        return 0;
    CHashGlblVar *global = (CHashGlblVar *)HashFind(
        "bootstrap_gr_direct_fb_active", Fs->hash_table, HTT_GLBL_VAR, 1);
    uint32_t *direct;
    if (!global || !global->data_addr || !*(uint64_t *)global->data_addr ||
        !guest_text_globals[12])
        return 0;
    direct = guest_graphics_direct_fb_surface();
    return direct && guest_text_globals[3] == (uint64_t)(uintptr_t)direct;
}
static void stock_startos_frame_mark(const char *stage) {
    if (stock_startos_probe_trace && stock_startos_frame_trace_count++ < 48) {
        char breadcrumb[160];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: frame[%llu] %s\n",
                 (unsigned long long)stock_startos_frame_trace_count, stage);
        zc_output(breadcrumb);
    }
}
static int64_t guest_task_frame_run(void) {
    if (guest_task_frame_active)
        return 0;
    stock_startos_frame_mark("transaction enter");
    /* The compositor always executes against the root module/task context.
     * A frame may be requested from a child task's Sleep/Refresh path, and
     * cooperative callbacks can return after task identity has changed. Keep
     * both the compiler context and guest TLS canonical before resolving any
     * source symbols. */
    guest_current = 0;
    Fs = &task;
    set_guest_task(guest_fibers[0].words);
    uint8_t *surface = guest_graphics_surface();
    uint32_t *rgba = guest_graphics_rgba_surface();
    CHashFun *present;
    uint64_t presented = 0;
    if (!guest_winmgr_tick_fun)
        guest_winmgr_tick_fun = (CHashFun *)HashFind(
            "BootstrapWinMgrTick", Fs->hash_table, HTT_FUN, 1);
    if (!surface || !rgba || !guest_winmgr_tick_fun ||
        !guest_winmgr_tick_fun->fun_ptr || guest_winmgr_tick_fun->argc ||
        (guest_winmgr_tick_fun->base.base.type & HTF_EXTERN) ||
        !zeal_fb_task_frame_begin(surface, rgba, 800, 600)) {
        stock_startos_frame_mark("frame begin unavailable");
        return 0;
    }
    stock_startos_frame_mark("frame begin complete");
    set_guest_task(guest_fibers[0].words);
    guest_task_frame_active = 1;
    guest_task_frame_rgba_ready = 0;
    /* TaskBridge's frame helpers are emitted before WinZBufUpdate's body.
     * Resolve the completed source function here so geometry/focus changes
     * cannot leave the previous full-screen window's occlusion cells behind. */
    CHashFun *z_update = (CHashFun *)HashFind(
        "WinZBufUpdate", Fs->hash_table, HTT_FUN, 1);
    stock_startos_frame_mark("z-buffer update enter");
    if (z_update && z_update->fun_ptr && !z_update->argc &&
        !(z_update->base.base.type & HTF_EXTERN))
        FFI_CALL_TOS_0(z_update->fun_ptr);
    stock_startos_frame_mark("z-buffer update return");
    stock_startos_frame_mark("manager tick enter");
    FFI_CALL_TOS_0(guest_winmgr_tick_fun->fun_ptr);
    stock_startos_frame_mark("manager tick return");
    /* Source frame callbacks must not leak a borrowed or stale task context
     * back into the host compositor. */
    guest_current = 0;
    Fs = &task;
    set_guest_task(guest_fibers[0].words);
    /* A stock source program may own text.fb_alias directly while
     * text.is_fb_busy is set. In that mode its writes already target scanout;
     * publishing our pre-tick staging copy would erase them. */
    if (guest_source_direct_framebuffer_active()) {
        uint32_t *direct = guest_graphics_direct_fb_surface();
        if (direct) {
            /* The source compiler's byte MemSet does not reliably initialize
             * this U32 framebuffer global. Seed the host-owned surface on the
             * first frame; subsequent application writes remain authoritative. */
            if (!guest_direct_fb_latched) {
                for (size_t i = 0; i < 800u * 600u; i++)
                    direct[i] = 0x00ffffffu;
                guest_direct_fb_latched = 1;
            }
            guest_direct_fb_frames++;
            guest_direct_fb_first_pixel = direct[0];
            guest_direct_fb_center_pixel = direct[300u * 800u + 400u];
            guest_direct_fb_nonzero = 0;
            for (size_t i = 0; i < 800u * 600u; i++)
                guest_direct_fb_nonzero += direct[i] != 0;
            memcpy(rgba, direct, 800u * 600u * sizeof(*rgba));
            presented = zeal_fb_task_frame_end(1) != 0;
            if (presented)
                guest_task_frame_count++;
        } else {
            guest_direct_fb_missing++;
            zeal_fb_task_frame_cancel();
        }
        guest_task_frame_active = 0;
        guest_task_frame_rgba_ready = 0;
        return presented;
    }
    guest_direct_fb_latched = 0;
    /* The source incremental screen pass must finish in the staging buffer
     * before scanout. Running it after frame_end caused visible pixel-by-pixel
     * updates when overlapping windows changed beneath one another. */
    present = (CHashFun *)HashFind(
        "BootstrapGrPresent", Fs->hash_table, HTT_FUN, 1);
    stock_startos_frame_mark("present enter");
    if (present && present->fun_ptr && !present->argc &&
        !(present->base.base.type & HTF_EXTERN))
        FFI_CALL_TOS_0(present->fun_ptr);
    stock_startos_frame_mark("present return");
    guest_mesh_overlay_sample_index = SIZE_MAX;
    guest_mesh_overlay_present();
    /* The editor is a full-screen top layer. Render after the source
     * compositor into the same staging plane that frame_end will present. */
    zeal_fb_task_frame_overlay_begin();
    (void)zc_source_editor_overlay_render(NULL);
    zeal_fb_task_frame_overlay_end();
    int use_rgba = guest_source_full_screen_active() ||
                   guest_task_frame_rgba_ready;
    if (use_rgba)
        guest_mesh_overlay_rgba_frames++;
    else
        guest_mesh_overlay_indexed_frames++;
    presented = zeal_fb_task_frame_end(use_rgba) != 0;
    stock_startos_frame_mark("transaction end");
    if (guest_mesh_overlay_sample_index != SIZE_MAX &&
        guest_mesh_overlay_sample_index < 800u * 600u && guest_fb_addr &&
        guest_fb_pitch >= 800u * sizeof(uint32_t)) {
        size_t y = guest_mesh_overlay_sample_index / 800u;
        size_t x = guest_mesh_overlay_sample_index % 800u;
        volatile uint32_t *scanout = (volatile uint32_t *)(uintptr_t)
            (guest_fb_addr + y * guest_fb_pitch + x * sizeof(uint32_t));
        guest_mesh_overlay_sample_scanout = *scanout;
    }
    if (presented)
        guest_task_frame_count++;
    guest_task_frame_active = 0;
    guest_task_frame_rgba_ready = 0;
    return presented;
}
static int64_t host_task_frame_run(int64_t *a) {
    unsigned caller = guest_current;
    int had_guest_task = guest_task_bound;
    (void)a;
    /* The compositor is rooted in the shell task. When WinMgrSleep calls
     * into it, switch the scheduler identity and ZealOS TLS together. */
    if (had_guest_task) {
        guest_current = 0;
        Fs = &task;
        set_guest_task(guest_fibers[0].words);
    }
    int64_t presented = guest_task_frame_run();
    if (had_guest_task && caller < GUEST_TASKS) {
        guest_current = caller;
        Fs = caller ? &guest_fibers[caller].compiler_task : &task;
        set_guest_task(guest_fibers[caller].words);
    }
    return presented;
}
static CMemberLst *guest_class_member(CHashClass *cls, const char *name);
static void host_gr_refresh_frame_rgba(CHashTable *table) {
    CHashGlblVar *gr_global, *raw_screen, *palette, *indexed_global;
    int64_t screen_zoom = 1;
    if (!guest_task_frame_active || !table)
        return;
    gr_global = (CHashGlblVar *)HashFind("gr", table, HTT_GLBL_VAR, 1);
    raw_screen = (CHashGlblVar *)HashFind(
        "bootstrap_present_raw", table, HTT_GLBL_VAR, 1);
    palette = (CHashGlblVar *)HashFind("gr_palette", table,
                                       HTT_GLBL_VAR, 1);
    if (!raw_screen || !raw_screen->data_addr || !palette ||
        !palette->data_addr ||
        host_managed_allocation_size_ptr((uintptr_t)raw_screen->data_addr) <
            800 * 600 * (int64_t)sizeof(uint32_t) ||
        host_managed_allocation_size_ptr((uintptr_t)palette->data_addr) <
            16 * (int64_t)sizeof(uint32_t))
        return;
    if (gr_global && gr_global->data_addr && gr_global->var_class &&
        gr_global->var_class->sz > 0 &&
        host_managed_allocation_size_ptr((uintptr_t)gr_global->data_addr) >=
            gr_global->var_class->sz) {
        CMemberLst *zoom_member = guest_class_member(
            gr_global->var_class, "screen_zoom");
        if (zoom_member && zoom_member->off >= 0 &&
            zoom_member->off <= gr_global->var_class->sz -
                (int64_t)sizeof(screen_zoom))
            memcpy(&screen_zoom,
                   (uint8_t *)gr_global->data_addr + zoom_member->off,
                   sizeof(screen_zoom));
    }
    indexed_global = (CHashGlblVar *)HashFind(
        screen_zoom == 1 ? "bootstrap_graphics_pixels" :
                           "bootstrap_zoom_pixels",
        table, HTT_GLBL_VAR, 1);
    if (!indexed_global || !indexed_global->data_addr ||
        host_managed_allocation_size_ptr(
            (uintptr_t)indexed_global->data_addr) < 800 * 600)
        return;
    const uint8_t *indices = indexed_global->data_addr;
    const uint32_t *colors = palette->data_addr;
    uint32_t *staged = raw_screen->data_addr;
    /* Rebuild the staged RGBA plane from the completed indexed CDC using the
     * active ZealOS palette. This keeps prior partial frames from leaving
     * stale color values in the host transaction. */
    for (size_t i = 0; i < 800u * 600u; i++) {
        uint8_t index = indices[i];
        if (index < 16)
            staged[i] = colors[index];
    }
}
static int64_t host_gr_text_update(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *background, *foreground;
    (void)a;
    if (!table)
        return 0;
    background = (CHashFun *)HashFind("GrUpdateTextBG", table,
                                     HTT_FUN, 1);
    foreground = (CHashFun *)HashFind("GrUpdateTextFG", table,
                                      HTT_FUN, 1);
    if (!background || !background->fun_ptr || background->argc ||
        (background->base.base.type & HTF_EXTERN) ||
        !foreground || !foreground->fun_ptr || foreground->argc ||
        (foreground->base.base.type & HTF_EXTERN))
        return 0;
    FFI_CALL_TOS_0(background->fun_ptr);
    FFI_CALL_TOS_0(foreground->fun_ptr);
    return 1;
}
static int64_t host_gr_screen_update(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *update;
    CHashFun *palette_set;
    CHashGlblVar *raw_screen;
    CHashGlblVar *standard_palette;
    CHashGlblVar *palette;
    (void)a;
    if (!table || !guest_fb_addr || guest_fb_width != 800 ||
        guest_fb_height != 600 || guest_fb_pitch != 800 * sizeof(uint32_t) ||
        guest_fb_bpp != 32)
        return 0;
    raw_screen = (CHashGlblVar *)HashFind(
        "bootstrap_present_raw", table, HTT_GLBL_VAR, 1);
    if (!raw_screen || !raw_screen->data_addr)
        return 0;
    /* Convert through the validated staging plane and keep source scanout
     * writes staged while a host frame is in progress. */
    guest_text_globals[2] = (uint64_t)(uintptr_t)raw_screen->data_addr;
    guest_text_globals[3] = guest_task_frame_active
        ? (uint64_t)(uintptr_t)raw_screen->data_addr
        : guest_fb_addr;
    guest_text_globals[9] = guest_fb_pitch * guest_fb_height;
    {
        palette_set = (CHashFun *)HashFind("GrPaletteSet", table,
                                           HTT_FUN, 1);
        standard_palette = (CHashGlblVar *)HashFind(
            "gr32_palette_std", table, HTT_GLBL_VAR, 1);
        palette = (CHashGlblVar *)HashFind("gr_palette", table,
                                           HTT_GLBL_VAR, 1);
        if (!palette || !palette->data_addr)
            return 0;
        /* Keep an already-selected ZealOS palette; supply the normal palette
         * only when the incremental startup path has left it all-zero. */
        uint32_t *colors = (uint32_t *)palette->data_addr;
        int has_color = 0;
        for (size_t i = 0; i < 16; i++)
            has_color |= colors[i] != 0;
        if (!has_color) {
            if (!palette_set || !palette_set->fun_ptr ||
                palette_set->argc != 1 ||
                (palette_set->base.base.type & HTF_EXTERN) ||
                !standard_palette || !standard_palette->data_addr)
                return 0;
            FFI_CALL_TOS_1(palette_set->fun_ptr,
                           (int64_t)(uintptr_t)standard_palette->data_addr);
        }
    }
    update = (CHashFun *)HashFind("GrUpdateScreen32", table,
                                  HTT_FUN, 1);
    if (!update || !update->fun_ptr || update->argc ||
        (update->base.base.type & HTF_EXTERN))
        return 0;
    FFI_CALL_TOS_0(update->fun_ptr);
    /* The upstream globals persist between calls. Restore the physical
     * framebuffer alias after the staged update so direct diagnostics and
     * non-frame source calls retain the normal Limine framebuffer contract. */
    if (guest_task_frame_active) {
        host_gr_refresh_frame_rgba(table);
        guest_task_frame_rgba_ready = 1;
        guest_text_globals[3] = guest_fb_addr;
    }
    return 1;
}
static int64_t host_gr_update_task_win(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *draw;
    CHashFun *redraw;
    CHashFun *terminal_state;
    if (!table || !a[0])
        return 0;
    draw = (CHashFun *)HashFind("GrUpdateTaskWin", table,
                                HTT_FUN, 1);
    if (!draw || !draw->fun_ptr || draw->argc != 1 ||
        (draw->base.base.type & HTF_EXTERN))
        return 0;
    FFI_CALL_TOS_1(draw->fun_ptr, a[0]);
    /* The graphics modules are loaded before DolDoc during boot. Keep the
     * normal GrUpdateTaskWin path, then explicitly run the fully loaded
     * document renderer for every registered user terminal. This makes their
     * visible frames independent of early forward stubs. */
    if (gui_terminal_active) {
        terminal_state = (CHashFun *)HashFind(
            "BootstrapGuiTerminalState", table, HTT_FUN, 1);
        redraw = (CHashFun *)HashFind("BootstrapGuiTerminalRedraw",
                                     table, HTT_FUN, 1);
        if (terminal_state && terminal_state->fun_ptr && terminal_state->argc == 1 &&
            !(terminal_state->base.base.type & HTF_EXTERN) &&
            FFI_CALL_TOS_1(terminal_state->fun_ptr, a[0]) &&
            redraw && redraw->fun_ptr && redraw->argc == 1 &&
            !(redraw->base.base.type & HTF_EXTERN)) {
            FFI_CALL_TOS_1(redraw->fun_ptr, a[0]);
        }
    }
    return 1;
}
static int64_t host_gr_update_tasks(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *update;
    (void)a;
    if (!table)
        return 0;
    update = (CHashFun *)HashFind("GrUpdateTasks", table,
                                  HTT_FUN, 1);
    if (!update || !update->fun_ptr || update->argc ||
        (update->base.base.type & HTF_EXTERN))
        return 0;
    if (stock_startos_probe_trace && stock_startos_window_trace_count < 64) {
        stock_startos_window_trace_count++;
        zc_output("stock-startos: GrUpdateTasks enter\n");
    }
    FFI_CALL_TOS_0(update->fun_ptr);
    if (stock_startos_probe_trace && stock_startos_window_trace_count < 64) {
        stock_startos_window_trace_count++;
        zc_output("stock-startos: GrUpdateTasks return\n");
    }
    return 1;
}
static int64_t host_gr_screen_full_update(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *update;
    (void)a;
    if (!table)
        return 0;
    update = (CHashFun *)HashFind("GrUpdateScreen", table,
                                  HTT_FUN, 1);
    if (!update || !update->fun_ptr || update->argc ||
        (update->base.base.type & HTF_EXTERN))
        return 0;
    if (stock_startos_probe_trace && stock_startos_window_trace_count < 64) {
        stock_startos_window_trace_count++;
        zc_output("stock-startos: GrUpdateScreen enter\n");
    }
    FFI_CALL_TOS_0(update->fun_ptr);
    if (stock_startos_probe_trace && stock_startos_window_trace_count < 64) {
        stock_startos_window_trace_count++;
        zc_output("stock-startos: GrUpdateScreen return\n");
    }
    if (guest_task_frame_active)
        host_gr_refresh_frame_rgba(table);
    if (guest_task_frame_active)
        guest_task_frame_rgba_ready = 1;
    return 1;
}
static int64_t host_ode_update_task(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *update;
    if (!table || !a[0])
        return 0;
    update = (CHashFun *)HashFind("ODEsUpdate", table, HTT_FUN, 1);
    if (!update || !update->fun_ptr || update->argc != 1 ||
        (update->base.base.type & HTF_EXTERN))
        return 0;
    FFI_CALL_TOS_1(update->fun_ptr, a[0]);
    return 1;
}
static int64_t host_gr_update_task_odes(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    CHashFun *update;
    CHashFun *ode_update;
    if (!table || !a[0])
        return 0;
    /* GrScreen may be loaded before MathODE. Its ODE wrapper cannot run until
     * the source integrator exists; calling the wrapper early resolves its
     * optional bridge from an incomplete source graph. */
    ode_update = (CHashFun *)HashFind("ODEsUpdate", table,
                                      HTT_FUN, 1);
    if (!ode_update || !ode_update->fun_ptr || ode_update->argc != 1 ||
        (ode_update->base.base.type & HTF_EXTERN))
        return 0;
    update = (CHashFun *)HashFind("GrUpdateTaskODEs", table,
                                  HTT_FUN, 1);
    if (!update || !update->fun_ptr || update->argc != 1 ||
        (update->base.base.type & HTF_EXTERN))
        return 0;
    FFI_CALL_TOS_1(update->fun_ptr, a[0]);
    return 1;
}
static int64_t host_doc_recalc(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    if (!table)
        return 0;
    CHashFun *fun = (CHashFun *)HashFind(
        "DocRecalc", table, HTT_FUN, 1);
    if (!fun || !fun->fun_ptr || fun->fun_ptr == guest_doc_recalc_stub ||
        fun->argc != 2 || (fun->base.base.type & HTF_EXTERN))
        return 0;
    return FFI_CALL_TOS_2(fun->fun_ptr, a[0], a[1]);
}
static int64_t host_doc_update_task_docs(int64_t *a) {
    CHashTable *table = host_active_task_hash_table();
    if (!table)
        return 0;
    if (gui_terminal_active) {
        CHashFun *available = (CHashFun *)HashFind(
            "BootstrapGuiTerminalDocumentsAvailable", table, HTT_FUN, 1);
        if (available && available->fun_ptr && available->argc == 1 &&
            !(available->base.base.type & HTF_EXTERN) &&
            !FFI_CALL_TOS_1(available->fun_ptr, a[0]))
            return 1;
    }
    CHashFun *fun = (CHashFun *)HashFind(
        "DocUpdateTaskDocs", table, HTT_FUN, 1);
    if (!fun || !fun->fun_ptr || fun->argc != 1 ||
        (fun->base.base.type & HTF_EXTERN))
        return 0;
    (void)FFI_CALL_TOS_1(fun->fun_ptr, a[0]);
    return 1;
}
static int64_t host_active_typed_globals(const char *name, const char *class_name) {
    CHashTable *table = host_active_task_hash_table();
    if (!table)
        return 0;
    for (int64_t instance = 1;; instance++) {
        CHashGlblVar *global = (CHashGlblVar *)HashFind((char *)name, table,
                                                        HTT_GLBL_VAR, instance);
        if (!global) return 0;
        if (global->data_addr && global->var_class && global->var_class->base.str &&
            !global->var_class->ptr_star_cnt && !global->dim.next &&
            !strcmp(global->var_class->base.str, class_name))
            return (int64_t)(uintptr_t)global->data_addr;
    }
}
static int64_t host_active_gr_globals(int64_t *a) {
    (void)a;
    return host_active_typed_globals("gr", "CGrGlobals");
}
static int64_t host_active_mouse_globals(int64_t *a) {
    (void)a;
    return host_active_typed_globals("mouse", "CMouseStateGlobals");
}
static int64_t host_active_mouse_hard_globals(int64_t *a) {
    (void)a;
    return host_active_typed_globals("mouse_hard", "CMouseHardStateGlobals");
}
static int64_t host_active_winmgr_globals(int64_t *a) {
    (void)a;
    return host_active_typed_globals("winmgr", "CWinMgrGlobals");
}
static int64_t host_set_winmgr_task(int64_t *a) {
    CHashGlblVar *global;
    int updated = 0;
    if (!Fs || !Fs->hash_table)
        return 0;
    /* TaskBridge is loaded at both KernelC and graphics stages. Functions
     * retain the data slot present when they were compiled; changing only
     * the newest slot leaves older hit-testing/frame code using sys_task as
     * its manager sentinel, so it can raise the background over applications. */
    for (int64_t instance = 1; (global = (CHashGlblVar *)HashFind(
             "sys_winmgr_task", Fs->hash_table, HTT_GLBL_VAR, instance)); instance++) {
        if (global->data_addr) {
            *(void **)global->data_addr = (void *)(uintptr_t)a[0];
            updated = 1;
        }
    }
    return updated;
}
static int64_t host_win_mouse_update(int64_t *a) {
    CHashFun *update;
    (void)a;
    if (!Fs || !Fs->hash_table)
        return 0;
    update = (CHashFun *)HashFind("WinMouseUpdate", Fs->hash_table,
                                  HTT_FUN, 1);
    if (!update || !update->fun_ptr || update->argc ||
        (update->base.base.type & HTF_EXTERN))
        return 0;
    FFI_CALL_TOS_0(update->fun_ptr);
    return 1;
}
static CMemberLst *guest_class_member(CHashClass *cls, const char *name) {
    for (CMemberLst *member = cls ? cls->members_lst : NULL; member;
         member = member->next) {
        if (member->str && !strcmp(member->str, name))
            return member;
    }
    return cls && cls->base_class ? guest_class_member(cls->base_class, name)
                                  : NULL;
}
struct arm_doc_form_field {
    const char *format;
    int64_t data, offset, elements, raw_type, pointer, is_array, is_internal;
};
struct arm_class_rep_field {
    const char *name, *type_name;
    int64_t offset, elements, raw_type, pointer, is_internal;
};
struct arm_class_meta_field {
    const char *name, *print_str;
    int64_t offset, default_val, has_default_val, has_percentile;
    double percentile;
    int64_t output_fun;
};
static CMemberLst *guest_form_member(CHashClass *cls, int64_t *index, unsigned depth) {
    if (!cls || depth > 32) return NULL;
    CMemberLst *member = guest_form_member(cls->base_class, index, depth + 1);
    if (member) return member;
    for (member = cls->members_lst; member; member = member->next)
        if ((*index)-- == 0) return member;
    return NULL;
}
static CHashClass *guest_class_rep_class(const char *name, int64_t types) {
    int64_t compiler_types = 0;
    if (types & 0x10) compiler_types |= HTT_CLASS;
    if (types & 0x40) compiler_types |= HTT_FUN;
    if (!name || !compiler_types || !Fs || !Fs->hash_table) return NULL;
    CHashClass *cls = (CHashClass *)HashFind((char *)name, Fs->hash_table,
                                             compiler_types, 1);
    for (unsigned depth = 0; cls && cls->fwd_class && depth < 32; depth++)
        cls = cls->fwd_class;
    return cls && !cls->fwd_class ? cls : NULL;
}
static int64_t host_class_rep_size(int64_t *a) {
    CHashClass *cls = guest_class_rep_class((const char *)(uintptr_t)a[0], a[1]);
    return cls ? cls->sz : -1;
}
static int64_t host_class_rep_field(int64_t *a) {
    CHashClass *cls = guest_class_rep_class((const char *)(uintptr_t)a[0], a[1]);
    int64_t index = a[2];
    if (!cls || index < 0 || !a[3]) return 0;
    CMemberLst *member = guest_form_member(cls, &index, 0);
    if (!member || !member->member_class) return 0;
    CHashClass *type = member->member_class;
    int64_t stars = type->ptr_star_cnt;
    if (stars < 0 || stars >= STAR_CNT) return 0;
    uintptr_t type_address = (uintptr_t)type;
    uintptr_t star_bytes = (uintptr_t)stars * sizeof(*type);
    if (type_address < star_bytes) return 0;
    type = (CHashClass *)(type_address - star_bytes);
    int opaque = 0;
    for (unsigned depth = 0; depth < 32; depth++) {
        uintptr_t address = (uintptr_t)type;
        int64_t first = (int64_t)address;
        int64_t last = (int64_t)(address + sizeof(*type) - 1);
        if (!type || address > UINTPTR_MAX - sizeof(*type) + 1 ||
            !host_check_ptr(&first) || !host_check_ptr(&last)) {
            opaque = 1;
            break;
        }
        if (!type->fwd_class) break;
        type = type->fwd_class;
        if (depth == 31) opaque = 1;
    }
    static const int raw_types[] = {0, 4, 5, 6, 7, 8, 9, 10, 11, 10, 14, 10};
    struct arm_class_rep_field *field = (void *)(uintptr_t)a[3];
    memset(field, 0, sizeof(*field));
    field->name = member->str;
    field->offset = member->off;
    field->elements = member->dim.total_cnt;
    field->pointer = stars;
    if (opaque) {
        /* Some compiler-only function-pointer metadata does not have the
         * ZealOS class layout. Display it as an opaque pointer or byte rather
         * than following an unvalidated metadata address. */
        field->type_name = "<opaque>";
        field->is_internal = 1;
        field->raw_type = stars ? 10 : 5;
        if (!stars) field->elements = 1;
        return 1;
    }
    field->type_name = type->base.str;
    field->is_internal = type->raw_type == RT_U0 ||
        (type->raw_type > 0 && type->raw_type <= RT_F64 && type->raw_type != RT_PTR);
    field->raw_type = type->raw_type == RT_U0 ? 3 :
        (field->is_internal ? raw_types[type->raw_type] : 0);
    return 1;
}
static int64_t host_doc_form_field(int64_t *a) {
    const char *name = (const char *)(uintptr_t)a[0];
    int64_t index = a[1];
    if (!name || index < 0) return 0;
    CHashClass *cls = (CHashClass *)HashFind(name, Fs->hash_table, HTT_CLASS, 1);
    CMemberLst *member = guest_form_member(cls, &index, 0);
    if (!member) return 0;
    if (!a[2]) return 1;
    struct arm_doc_form_field *field = (void *)(uintptr_t)a[2];
    memset(field, 0, sizeof(*field));
    for (CMemberMeta *meta = member->meta; meta; meta = meta->next) {
        if (!strcmp(meta->name, "format")) field->format = meta->string;
        if (!strcmp(meta->name, "data"))
            field->data = meta->string ? (int64_t)(uintptr_t)meta->string : meta->value;
    }
    /* The source renderer uses ZealOS's raw-type IDs, not Aiwnios's IDs. */
    static const int raw_types[] = {0, 4, 5, 6, 7, 8, 9, 10, 11, 10, 14, 10};
    CHashClass *type = member->member_class;
    field->offset = member->off;
    field->elements = member->dim.total_cnt;
    field->pointer = type->ptr_star_cnt;
    field->is_array = member->dim.next != NULL;
    field->is_internal = type->raw_type > 0 && type->raw_type <= RT_F64 &&
                         type->raw_type != RT_PTR;
    field->raw_type = field->is_internal ? raw_types[type->raw_type] : 0;
    return 1;
}
static int64_t host_class_meta_field(int64_t *a) {
    const char *name = (const char *)(uintptr_t)a[0];
    int64_t index = a[1];
    if (!name || index < 0 || !a[2]) return 0;
    CHashClass *cls = (CHashClass *)HashFind((char *)name, Fs->hash_table,
                                             HTT_CLASS, 1);
    CMemberLst *member = cls ? cls->members_lst : NULL;
    while (member && index-- > 0) member = member->next;
    if (!member) return 0;
    struct arm_class_meta_field *field =
        (struct arm_class_meta_field *)(uintptr_t)a[2];
    memset(field, 0, sizeof(*field));
    field->name = member->str;
    field->offset = member->off;
    for (CMemberMeta *meta = member->meta; meta; meta = meta->next) {
        if (!strcmp(meta->name, "print_str") && meta->kind == 1)
            field->print_str = meta->string;
        else if (!strcmp(meta->name, "default_val") && meta->kind == 0) {
            field->default_val = meta->value;
            field->has_default_val = 1;
        } else if (!strcmp(meta->name, "percentile") && meta->kind == 2) {
            field->percentile = meta->f64;
            field->has_percentile = 1;
        } else if (!strcmp(meta->name, "output_fun") && meta->kind == 0)
            field->output_fun = meta->value;
    }
    return 1;
}
static int guest_store_i64_member(void *data, CHashClass *cls,
                                  CMemberLst *member, int64_t value) {
    int64_t size;
    if (!data || !cls || !member || !member->member_class ||
        member->off < 0 || member->off > cls->sz)
        return 0;
    size = member->member_class->sz;
    if (size <= 0 || size > (int64_t)sizeof(value) ||
        member->off > cls->sz - size)
        return 0;
    memcpy((uint8_t *)data + member->off, &value, (size_t)size);
    return 1;
}
static int guest_load_i64_member(const void *data, CHashClass *cls,
                                CMemberLst *member, int64_t *value) {
    int64_t size;
    if (!data || !cls || !member || !member->member_class || !value ||
        member->off < 0 || member->off > cls->sz)
        return 0;
    size = member->member_class->sz;
    if (size <= 0 || size > (int64_t)sizeof(*value) ||
        member->off > cls->sz - size)
        return 0;
    *value = 0;
    memcpy(value, (const uint8_t *)data + member->off, (size_t)size);
    return 1;
}
static int guest_member_path_i64(const void *data, CHashClass *cls,
                                 const char *outer, const char *inner,
                                 int64_t *value) {
    CMemberLst *member = guest_class_member(cls, outer);
    if (!member || !member->member_class || !data || member->off < 0 ||
        member->off > cls->sz - member->member_class->sz)
        return 0;
    CMemberLst *field = guest_class_member(member->member_class, inner);
    return guest_load_i64_member((const uint8_t *)data + member->off,
                                 member->member_class, field, value);
}
static int guest_member_path_store_i64(void *data, CHashClass *cls,
                                       const char *outer, const char *inner,
                                       int64_t value) {
    CMemberLst *member = guest_class_member(cls, outer);
    if (!member || !member->member_class || !data || member->off < 0 ||
        member->off > cls->sz - member->member_class->sz)
        return 0;
    CMemberLst *field = guest_class_member(member->member_class, inner);
    return guest_store_i64_member((uint8_t *)data + member->off,
                                  member->member_class, field, value);
}
static int guest_member_path_f64(const void *data, CHashClass *cls,
                                 const char *outer, const char *inner,
                                 double *value) {
    CMemberLst *member = guest_class_member(cls, outer);
    if (!member || !member->member_class || !data || member->off < 0 ||
        member->off > cls->sz - member->member_class->sz)
        return 0;
    CMemberLst *field = guest_class_member(member->member_class, inner);
    if (!field || !field->member_class ||
        field->member_class->sz != (int64_t)sizeof(*value) ||
        field->off < 0 ||
        field->off > member->member_class->sz - (int64_t)sizeof(*value))
        return 0;
    memcpy(value, (const uint8_t *)data + member->off + field->off,
           sizeof(*value));
    return 1;
}
static int guest_global_i64(CHashTable *table, const char *name, int64_t *value) {
    CHashGlblVar *global = table ? (CHashGlblVar *)HashFind((char *)name, table,
                                                             HTT_GLBL_VAR, 1)
                                  : NULL;
    if (!global || !global->data_addr || !global->var_class ||
        global->var_class->sz <= 0 || global->var_class->sz > sizeof(*value))
        return 0;
    *value = 0;
    memcpy(value, global->data_addr, (size_t)global->var_class->sz);
    return 1;
}
static int64_t host_mouse_state_update(int64_t *a) {
    CHashGlblVar *global;
    CHashGlblVar *hard_global;
    CMemberLst *pos, *pos_x, *pos_y, *pos_text, *text_x, *text_y, *timestamp;
    CMemberLst *installed;
    CHashClass *cls, *pos_cls, *text_cls;
    int64_t pos_x_off, pos_y_off, text_x_off, text_y_off;
    uint8_t *data;
    if (!Fs || !Fs->hash_table)
        return 0;
    global = (CHashGlblVar *)HashFind("mouse", Fs->hash_table,
                                      HTT_GLBL_VAR, 1);
    if (!global || !global->data_addr)
        return 0;
    pos = guest_class_member(global->var_class, "pos");
    pos_text = guest_class_member(global->var_class, "pos_text");
    timestamp = guest_class_member(global->var_class, "timestamp");
    pos_x = pos ? guest_class_member(pos->member_class, "x") : NULL;
    pos_y = pos ? guest_class_member(pos->member_class, "y") : NULL;
    text_x = pos_text ? guest_class_member(pos_text->member_class, "x") : NULL;
    text_y = pos_text ? guest_class_member(pos_text->member_class, "y") : NULL;
    if (!pos_x || !pos_y || !text_x || !text_y || !timestamp)
        return 0;
    cls = global->var_class;
    pos_cls = pos ? pos->member_class : NULL;
    text_cls = pos_text ? pos_text->member_class : NULL;
    if (!cls || !pos_cls || !text_cls || pos->off < 0 || pos_text->off < 0 ||
        timestamp->off < 0 || pos_cls->sz < (int64_t)sizeof(int64_t) * 2 ||
        text_cls->sz < (int64_t)sizeof(int64_t) * 2 ||
        pos->off > cls->sz - pos_cls->sz ||
        pos_text->off > cls->sz - text_cls->sz ||
        timestamp->off > cls->sz - (int64_t)sizeof(int64_t) ||
        pos_x->off < 0 || pos_x->off > pos_cls->sz - (int64_t)sizeof(int64_t) ||
        pos_y->off < 0 || pos_y->off > pos_cls->sz - (int64_t)sizeof(int64_t) ||
        text_x->off < 0 || text_x->off > text_cls->sz - (int64_t)sizeof(int64_t) ||
        text_y->off < 0 || text_y->off > text_cls->sz - (int64_t)sizeof(int64_t))
        return 0;
    pos_x_off = pos->off + pos_x->off;
    pos_y_off = pos->off + pos_y->off;
    text_x_off = pos_text->off + text_x->off;
    text_y_off = pos_text->off + text_y->off;
    data = global->data_addr;
    *(int64_t *)(data + pos_x_off) = a[0];
    *(int64_t *)(data + pos_y_off) = a[1];
    *(int64_t *)(data + text_x_off) = a[2];
    *(int64_t *)(data + text_y_off) = a[3];
    *(int64_t *)(data + timestamp->off) = a[4];
    hard_global = (CHashGlblVar *)HashFind("mouse_hard", Fs->hash_table,
                                           HTT_GLBL_VAR, 1);
    if (hard_global && hard_global->data_addr) {
        installed = guest_class_member(hard_global->var_class, "installed");
        guest_store_i64_member(hard_global->data_addr,
                               hard_global->var_class, installed, 1);
    }
    return 1;
}
static int64_t host_mouse_buttons_update(int64_t *a) {
    CHashGlblVar *global;
    CMemberLst *scan_code;
    int64_t value;
    if (!Fs || !Fs->hash_table)
        return 0;
    global = (CHashGlblVar *)HashFind("kbd", Fs->hash_table,
                                     HTT_GLBL_VAR, 1);
    if (!global || !global->data_addr || !global->var_class ||
        global->var_class->sz < (int64_t)sizeof(value))
        return 0;
    scan_code = guest_class_member(global->var_class, "scan_code");
    if (!scan_code || scan_code->off < 0 ||
        scan_code->off > global->var_class->sz - (int64_t)sizeof(value))
        return 0;
    memcpy(&value, (uint8_t *)global->data_addr + scan_code->off,
           sizeof(value));
    value = (a[0] ? (int64_t)((uint64_t)value | (1ull << 16))
                  : (int64_t)((uint64_t)value & ~(1ull << 16)));
    value = (a[1] ? (int64_t)((uint64_t)value | (1ull << 17))
                  : (int64_t)((uint64_t)value & ~(1ull << 17)));
    return guest_store_i64_member(global->data_addr, global->var_class,
                                  scan_code, value);
}
static int64_t host_fb_text_span(int64_t *a) {
    uint32_t lr = (uint32_t)a[6], tb = (uint32_t)a[7];
    uint32_t *plane = guest_text_plane(a[8], a[9], 75);
    if (!plane || a[9] != 100)
        return 0;
    return (int64_t)zeal_fb_text_span(a[0], a[1], a[2], (uint32_t)a[3],
                                      (const void *)(uintptr_t)a[4], (int)a[5],
                                      lr & 0xffffu, lr >> 16,
                                      tb & 0xffffu, tb >> 16, plane, a[9]);
}
static int64_t host_fb_text_cells_drawn(int64_t *a) {
    (void)a;
    return (int64_t)zeal_fb_text_cells_drawn();
}
static int64_t host_fb_text_pixel(int64_t *a) {
    return zeal_fb_text_pixel(a[0], a[1]);
}
static int64_t host_fb_text_char(int64_t *a) {
    uint32_t *plane = guest_text_plane(a[6], a[7], 75);
    if (!plane || a[7] != 100)
        return 0;
    return zeal_fb_text_char(a[0], a[1], (uint32_t)a[2], (int)a[3],
                             (uint32_t)a[4], (uint32_t)a[5], plane, a[7]);
}
static int64_t host_fb_text_fill(int64_t *a) {
    uint32_t *plane = guest_text_plane(a[6], a[7], 75);
    if (!plane || a[7] != 100)
        return -1;
    return zeal_fb_text_fill(a[0], a[1], a[2], (uint32_t)a[3],
                             (uint32_t)a[4], (uint32_t)a[5], plane, a[7]);
}
static int64_t host_fb_text_rect(int64_t *a) {
    uint32_t *plane = guest_text_plane(a[5], a[6], 75);
    if (!plane || a[6] != 100)
        return 0;
    return (int64_t)zeal_fb_text_rect(a[0], a[1], a[2], a[3],
                                      (uint32_t)a[4], plane, a[6]);
}
static int64_t host_fb_text_flush(int64_t *a) {
    uint32_t *plane = guest_text_plane(a[0], a[1], a[2]);
    if (!plane || a[1] != 100 || a[2] != 75)
        return 0;
    return (int64_t)zeal_fb_text_flush(plane, a[1], a[2]);
}
static int64_t host_fb_text_flush_rect(int64_t *a) {
    uint32_t *plane = guest_text_plane(a[0], a[1], 75);
    if (!plane || a[1] != 100)
        return 0;
    return (int64_t)zeal_fb_text_flush_rect(plane, a[1], a[2], a[3], a[4], a[5]);
}
static int64_t host_fb_graph_plot(int64_t *a) {
    return (int64_t)zeal_fb_graph_plot(a[0], a[1], (uint32_t)a[2],
                                       a[3], a[4], a[5], a[6],
                                       (uint16_t)a[7]);
}
static int64_t host_fb_graph_color(int64_t *a) {
    return (int64_t)zeal_fb_graph_color((uint32_t)a[0]);
}
static int64_t host_fb_graph_palette_set(int64_t *a) {
    zeal_fb_graph_palette_set((const uint8_t *)(uintptr_t)a[0]);
    return 0;
}
static int64_t host_fb_set_win_z_buffer(int64_t *a) {
    zeal_fb_set_win_z_buffer((const uint16_t *)(uintptr_t)a[0]);
    return 0;
}
static int64_t host_fb_set_win_pixel_z_buffer(int64_t *a) {
    zeal_fb_set_win_pixel_z_buffer((const uint16_t *)(uintptr_t)a[0]);
    return 0;
}
static int64_t host_fb_graph_rect(int64_t *a) {
    return (int64_t)zeal_fb_graph_rect(a[0], a[1], a[2], a[3],
                                       (uint32_t)a[4], a[5], a[6], a[7], a[8],
                                       (uint16_t)a[9]);
}
static int64_t host_fb_graph_text(int64_t *a) {
    return (int64_t)zeal_fb_graph_text(a[0], a[1], (uint32_t)a[2],
                                       a[3], a[4], a[5], a[6],
                                       (const char *)(uintptr_t)a[7],
                                       (uint16_t)a[8]);
}
static int64_t host_fb_graph_line(int64_t *a) {
    return (int64_t)zeal_fb_graph_line(a[0], a[1], a[2], a[3],
                                       (uint32_t)a[4], a[5], a[6],
                                       a[7], a[8], a[9], a[10],
                                       (uint16_t)a[11]);
}
static int64_t host_fb_screen_width(int64_t *a) {
    (void)a;
    return (int64_t)zeal_fb_screen_width();
}
static int64_t host_fb_screen_height(int64_t *a) {
    (void)a;
    return (int64_t)zeal_fb_screen_height();
}
static void set_guest_task(void *p) {
    /* Aiwnios' ARM64 IC_FS/IC_GS lowering addresses the current-task base
     * through X28. Keep it in step with TPIDR_EL1, which the C runtime uses
     * for host-side Fs() access. The kernel is built with -ffixed-x28, so
     * this assignment remains live across the C helper return. */
    __asm__ volatile("mov x28, %0\n\tmsr tpidr_el1, %0\n\tisb"
                     : : "r"(p) : "memory");
}
static int64_t host_fs(int64_t *a) {
    void *p;
    (void)a;
    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(p));
    if (!guest_task_bound || p != guest_fibers[guest_current].words ||
        guest_fibers[guest_current].state != GUEST_RUNNABLE)
        zc_fail("current guest task is unavailable");
    return (int64_t)(uintptr_t)p;
}
/* CCPU stand-in for KeyDev Ctrl-Alt hooks; only idle_task is consulted. */
static uint8_t guest_cpu[512];
static int64_t host_gs(int64_t *a) {
    (void)a;
    return (int64_t)(uintptr_t)(guest_cpu_structs ? guest_cpu_structs
                                                  : guest_cpu);
}
static void guest_unwind_enter(struct guest_unwind *scope,
                                void (*cleanup)(struct guest_unwind *),
                                jmp_buf *landing) {
    struct guest_fiber *f = &guest_fibers[guest_current];
    *scope = (struct guest_unwind){
        .previous = f->unwind, .top = f->except_top, .caught = f->except_caught,
        .cleanup = cleanup, .landing = landing,
        .previous_ch = *(int64_t *)((unsigned char *)f->words + guest_except_ch_off),
        .previous_catch = *(uint8_t *)((unsigned char *)f->words + guest_catch_except_off)
    };
    scope->irq_flags = (uint64_t)host_rflags_get(NULL);
    scope->irq_depth = f->irq_flags_depth;
    memcpy(scope->irq_stack, f->irq_flags_stack, sizeof(scope->irq_stack));
    f->unwind = scope;
}
static void guest_unwind_flags(struct guest_unwind *scope) {
    struct guest_fiber *f = &guest_fibers[guest_current];
    f->irq_flags_depth = scope->irq_depth;
    memcpy(f->irq_flags_stack, scope->irq_stack, sizeof(scope->irq_stack));
    int64_t flags = (int64_t)scope->irq_flags;
    f->irq_flags_live = scope->irq_flags;
    host_rflags_set(&flags);
}
static void guest_unwind_leave(struct guest_unwind *scope) {
    struct guest_fiber *f = &guest_fibers[guest_current];
    if (f->unwind != scope) {
        fprintf(stderr, "guest_unwind mismatch task=%u expected=%p current=%p expected_prev=%p current_prev=%p cleanup=%p ret=%p sp=%p\n",
                guest_current, (void *)scope, (void *)f->unwind,
                (void *)scope->previous,
                f->unwind ? (void *)f->unwind->previous : NULL,
                (void *)scope->cleanup, __builtin_return_address(0),
                __builtin_frame_address(0));
        zc_fail("native exception scope order mismatch");
    }
    /* A scope being abandoned cannot leave pads whose saved stacks belong
     * to it. Well-formed normal returns already removed these pads. */
    while (f->except_top != scope->top) {
        struct guest_exception *pad = f->except_top;
        if (!pad) zc_fail("native exception scope lost its guest handler");
        f->except_top = pad->next;
        free(pad);
    }
    while (f->except_caught != scope->caught) {
        struct guest_exception *pad = f->except_caught;
        if (!pad) zc_fail("native exception scope lost its outer catch");
        f->except_caught = pad->caught_previous;
        free(pad);
    }
    f->unwind = scope->previous;
    if (scope->cleanup)
        scope->cleanup(scope);
}
static void guest_unwind_handled(struct guest_unwind *scope, int64_t code) {
    struct guest_fiber *f = &guest_fibers[guest_current];
    *(int64_t *)((unsigned char *)f->words + guest_except_ch_off) =
        scope->caught ? scope->previous_ch : code;
    *(uint8_t *)((unsigned char *)f->words + guest_catch_except_off) =
        scope->caught ? scope->previous_catch : 0;
}
static void guest_unwind_abandon(struct guest_unwind *scope) {
    guest_unwind_leave(scope);
    guest_unwind_flags(scope);
}
static void guest_unwind_all(void) {
    if (guest_task_bound)
        while (guest_fibers[guest_current].unwind)
            guest_unwind_abandon(guest_fibers[guest_current].unwind);
}
static int64_t host_sys_try(int64_t *a) {
    (void)a;
    if (!guest_task_bound || guest_fibers[guest_current].state != GUEST_RUNNABLE)
        zc_fail("SysTry outside a guest task");
    struct guest_fiber *f = &guest_fibers[guest_current];
    struct guest_exception *pad = __AIWNIOS_CAlloc(sizeof(*pad), &f->heap_owner);
    unsigned top_depth = f->except_top ? f->except_top->depth : 0;
    unsigned caught_depth = f->except_caught ? f->except_caught->depth : 0;
    pad->depth = (top_depth > caught_depth ? top_depth : caught_depth) + 1;
    pad->previous_catch = *(uint8_t *)((unsigned char *)f->words + guest_catch_except_off);
    pad->previous_ch = *(int64_t *)((unsigned char *)f->words + guest_except_ch_off);
    pad->next = f->except_top;
    pad->unwind = f->unwind;
    pad->irq_flags = (uint64_t)host_rflags_get(NULL);
    pad->irq_depth = f->irq_flags_depth;
    memcpy(pad->irq_stack, f->irq_flags_stack, sizeof(pad->irq_stack));
    f->except_top = pad;
    return (int64_t)(uintptr_t)pad->context;
}
static int64_t host_sys_untry(int64_t *a) {
    (void)a;
    struct guest_fiber *f = &guest_fibers[guest_current];
    struct guest_exception *pad = f->except_top;
    if (!guest_task_bound || !pad)
        zc_fail("SysUntry without SysTry");
    f->except_top = pad->next;
    __AIWNIOS_Free(pad);
    return 0;
}
static void guest_raise(int64_t code) {
    struct guest_fiber *f = &guest_fibers[guest_current];
    struct guest_exception *pad = guest_task_bound ? f->except_top : NULL;
    struct guest_unwind *target = pad ? pad->unwind : NULL;
    while (guest_task_bound && f->unwind != target) {
        struct guest_unwind *scope = f->unwind;
        if (!scope)
            zc_fail("guest catch has an abandoned native scope");
        if (scope->landing) {
            if (compiler_recovery_active) {
                /* A preprocessor expression escaped its guest handler.
                 * Restore the parser checkpoint before freeing its objects. */
                compiler_recovery_exception = code;
                compiler_recovery_active = 0;
                longjmp(compiler_recovery_guard, 1);
            }
            scope->exception = code;
            longjmp(*scope->landing, 1);
        }
        guest_unwind_abandon(scope);
    }
    if (!pad) {
        const char *task_name = guest_task_bound
            ? (const char *)((unsigned char *)f->words + guest_name_off)
            : "unbound";
        uintptr_t return_pc = (uintptr_t)__builtin_return_address(0);
        uintptr_t function_offset = 0;
        const char *function = zc_debug_function_for_pc(return_pc,
                                                        &function_offset);
        printf("zc: uncaught exception detail code=%ld task=%s index=%u pc=0x%lx function=%s+0x%lx\n",
               (long)code, task_name, guest_current,
               (unsigned long)return_pc, function ? function : "unknown",
               (unsigned long)function_offset);
        zc_fail("uncaught guest exception");
    }
    /* A catch already unwound past the next handler cannot remain active.
     * Keep an outer catch when a nested try inside it throws. */
    while (f->except_caught && f->except_caught->depth >= pad->depth) {
        struct guest_exception *old = f->except_caught;
        f->except_caught = old->caught_previous;
        __AIWNIOS_Free(old);
    }
    f->except_top = pad->next;
    pad->caught_previous = f->except_caught;
    f->except_caught = pad;
    *(int64_t *)((unsigned char *)f->words + guest_except_ch_off) = code;
    *(uint8_t *)((unsigned char *)f->words + guest_catch_except_off) = 0;
    memcpy(f->throw_context, pad->context, sizeof(f->throw_context));
    f->irq_flags_depth = pad->irq_depth;
    memcpy(f->irq_flags_stack, pad->irq_stack, sizeof(pad->irq_stack));
    int64_t flags = (int64_t)pad->irq_flags;
    f->irq_flags_live = pad->irq_flags;
    host_rflags_set(&flags);
    longjmp(f->throw_context, 1);
}
static int64_t host_guest_throw(int64_t *a) {
    guest_raise(a[0]);
}
static int64_t host_end_catch(int64_t *a) {
    (void)a;
    struct guest_fiber *f = &guest_fibers[guest_current];
    struct guest_exception *pad = guest_task_bound ? f->except_caught : NULL;
    if (!pad)
        zc_fail("EndCatch without a catch");
    uint8_t *caught = (uint8_t *)f->words + guest_catch_except_off;
    if (!*caught) {
        int64_t code = *(int64_t *)((unsigned char *)f->words + guest_except_ch_off);
        int64_t args[2] = {code, 0};
        host_guest_throw(args);
    }
    *caught = pad->caught_previous ? pad->previous_catch : 0;
    if (pad->caught_previous)
        *(int64_t *)((unsigned char *)f->words + guest_except_ch_off) = pad->previous_ch;
    f->except_caught = pad->caught_previous;
    __AIWNIOS_Free(pad);
    return 0;
}
#define GUEST_SUSPENDED (1u << 2) /* TASKf_SUSPENDED in pinned KernelA.HH */
#define GUEST_KILL_TASK (1u << 1) /* TASKf_KILL_TASK */
#define GUEST_IDLE (1u << 3) /* TASKf_IDLE in pinned KernelA.HH */
#define GUEST_CMD_LINE_PROMPT (1u << 4) /* TASKf_CMD_LINE_PROMPT */
#define GUEST_FILTER_INPUT (1u << 6)
#define GUEST_AWAITING_MESSAGE (1u << 9)
#define GUEST_WIF_SELF_KEY_DESC (1u << 12) /* WIf_SELF_KEY_DESC in KernelA.HH */
#define GUEST_SCF_KEY_DESC (1ull << 31) /* SCf_KEY_DESC in KernelA.HH */
#define GUEST_JOBF_WAKE_MASTER (1u << 0)
#define GUEST_JOBF_FOCUS_MASTER (1u << 1)
#define GUEST_JOBF_EXIT_ON_COMPLETE (1u << 2)
#define GUEST_JOBF_DONT_FILTER (1u << 3)
#define GUEST_JOBF_HIGHEST_PRIORITY (1u << 4)
#define GUEST_JOBF_DONE (1u << 5)
#define GUEST_JOBF_DISPATCHED (1u << 6)
#define GUEST_JOBF_FREE_ON_COMPLETE (1u << 7)
#define GUEST_JOBF_ADD_TO_QUE (1u << 8)
/* Internal requests may bypass root UI messages; normal TaskExe keeps FIFO. */
#define GUEST_JOBF_SYSTEM_REQUEST (UINT64_C(1) << 62)
#define GUEST_JOBT_TEXT_INPUT 0
#define GUEST_JOBT_MESSAGE 1
#define GUEST_JOBT_EXE_STR 2
#define GUEST_JOBT_CALL 3
#define GUEST_JOBT_SPAWN_TASK 4
static uint32_t *guest_flags(struct guest_fiber *f) {
    return (uint32_t *)((unsigned char *)f->words + guest_flags_off);
}
static int dispatch_blocks_current(void) {
    return guest_task_exe_active ||
           (guest_task_bound && guest_fibers[guest_current].source_job_active) ||
           (guest_job_call_active && guest_current == GUEST_EXECUTIVE);
}
static int valid_guest_task(void *task);
static struct guest_fiber *find_guest_task(void *task);
static struct guest_fiber *guest_popup_parent(struct guest_fiber *child) {
    void *parent_task = *(void **)((unsigned char *)child->words + guest_parent_off);
    struct guest_fiber *parent = find_guest_task(parent_task);
    if (!parent || !valid_guest_task(parent_task) ||
        *(void **)((unsigned char *)parent->words + guest_popup_off) != child->words)
        return NULL;
    return parent;
}
static struct guest_fiber *guest_popup_child(struct guest_fiber *parent) {
    void *child_task = *(void **)((unsigned char *)parent->words + guest_popup_off);
    struct guest_fiber *child = find_guest_task(child_task);
    return child && valid_guest_task(child_task) &&
           *(void **)((unsigned char *)child->words + guest_parent_off) == parent->words
        ? child : NULL;
}
static int64_t host_task_yield(int64_t *a);
static int64_t host_time_cal(int64_t *a);
static int64_t host_rflags_get(int64_t *a);
static int64_t host_rflags_set(int64_t *a);
static int64_t host_jobs_handler(int64_t *a);
static int64_t host_jobs_handler_mode(int64_t *a, int system_only);
static uint64_t counter_now(void);
static uint64_t deadline_after_milliseconds(uint64_t milliseconds);
static int64_t poll_guest_keys(void);
static uint64_t guest_ctrl_alt_callback(int64_t index);
static int guest_ctrl_alt_callback_in_irq(int64_t index);
static void host_guest_break_current_task(void);
static void guest_process_ctrl_alt_break(void);
static int64_t host_flush_messages(int64_t *a);
static void guest_executive_loop(void) __attribute__((noreturn));
static void guest_input_filter_loop(void);
static struct guest_job *guest_job_head(struct guest_fiber *f) {
    return (void *)((unsigned char *)f->words + guest_server_ctrl_off);
}
static struct guest_job *guest_done_head(struct guest_fiber *f) {
    return (void *)((unsigned char *)f->words + guest_server_ctrl_off + 16);
}
static void guest_job_insert(struct guest_job *head, struct guest_job *job) {
    job->next = head;
    job->last = head->last;
    head->last->next = job;
    head->last = job;
}
static void guest_job_unlink(struct guest_job *job) {
    job->last->next = job->next;
    job->next->last = job->last;
    job->next = job->last = NULL;
}
/* KernelB's queue intrinsics use the same first two pointer fields for
 * CQueue, CJob, and the embedded CJobCtrl sentinels. */
struct guest_queue { struct guest_queue *next, *last; };
static int64_t host_queue_init(int64_t *a) {
    struct guest_queue *head = (void *)(uintptr_t)a[0];
    if (!head)
        zc_fail("QueueInit requires a head");
    head->next = head->last = head;
    return 0;
}
static int64_t host_queue_insert(int64_t *a) {
    struct guest_queue *entry = (void *)(uintptr_t)a[0];
    struct guest_queue *pred = (void *)(uintptr_t)a[1];
    if (!entry || !pred || !pred->next || pred->next->last != pred)
        zc_fail("QueueInsert requires a linked predecessor");
    entry->next = pred->next;
    entry->last = pred;
    pred->next->last = entry;
    pred->next = entry;
    return 0;
}
static int64_t host_queue_insert_rev(int64_t *a) {
    struct guest_queue *entry = (void *)(uintptr_t)a[0];
    struct guest_queue *succ = (void *)(uintptr_t)a[1];
    if (!entry || !succ || !succ->last || succ->last->next != succ)
        zc_fail("QueueInsertRev requires a linked successor");
    entry->last = succ->last;
    entry->next = succ;
    succ->last->next = entry;
    succ->last = entry;
    return 0;
}
static int64_t host_queue_remove(int64_t *a) {
    struct guest_queue *entry = (void *)(uintptr_t)a[0];
    if (!entry || !entry->next || !entry->last || entry->next == entry ||
        entry->last->next != entry || entry->next->last != entry)
        zc_fail("QueueRemove requires a linked entry");
    /* Observe X-Caliber key jobs at the same guest queue boundary used by
     * stock MessageScan. This avoids binding or changing MessageScan itself. */
    for (unsigned i = 0; i < GUEST_JOBS_MAX; i++) {
        struct guest_job *job = guest_tracked_jobs[i];
        if (job != (struct guest_job *)entry ||
            job->job_code != GUEST_JOBT_MESSAGE ||
            (job->message_code != 2 && job->message_code != 3) ||
            !job->ctrl || guest_server_ctrl_off < 0)
            continue;
        struct guest_fiber *recipient = find_guest_task(
            (unsigned char *)job->ctrl - guest_server_ctrl_off);
        if (recipient && !strcmp((const char *)((unsigned char *)recipient->words +
                                                guest_name_off), "X-Caliber")) {
            guest_xcal_key_dequeues++;
            guest_xcal_last_dequeue_code = job->message_code;
            guest_xcal_last_dequeue_ch = job->aux1;
            guest_xcal_last_dequeue_scan = job->aux2;
            guest_xcal_last_dequeue_task = (int64_t)(recipient - guest_fibers);
            fprintf(stderr,
                    "xcal_guest_dequeue task=%ld type=%ld ch=%ld scan=0x%016lx\n",
                    (long)guest_xcal_last_dequeue_task,
                    (long)guest_xcal_last_dequeue_code,
                    (long)guest_xcal_last_dequeue_ch,
                    (unsigned long)guest_xcal_last_dequeue_scan);
        }
        break;
    }
    entry->last->next = entry->next;
    entry->next->last = entry->last;
    entry->next = entry->last = NULL;
    return 0;
}
static void guest_job_track(struct guest_job *job) {
    for (unsigned i = 0; i < GUEST_JOBS_MAX; i++) {
        if (!guest_tracked_jobs[i]) {
            guest_tracked_jobs[i] = job;
            guest_job_count++;
            return;
        }
    }
    zc_fail("guest tracked job table full");
}
static int guest_job_untrack(struct guest_job *job) {
    for (unsigned i = 0; i < GUEST_JOBS_MAX; i++) {
        if (guest_tracked_jobs[i] == job) {
            guest_tracked_jobs[i] = NULL;
            guest_job_count--;
            return 1;
        }
    }
    return 0;
}
static void guest_job_delete(struct guest_job *job) {
    (void)guest_job_untrack(job);
    if (job->aux_str)
        __AIWNIOS_Free(job->aux_str);
    __AIWNIOS_Free(job);
}
static int64_t host_job_del(int64_t *a) {
    struct guest_job *job = (void *)(uintptr_t)a[0];
    if (!job)
        zc_fail("JobDel requires a job");
    if (job->next || job->last)
        zc_fail("JobDel requires a detached job");
    if (MSize(job) != sizeof(*job))
        zc_fail("JobDel requires a guest job allocation");
    if (job->job_code == GUEST_JOBT_MESSAGE &&
        (job->message_code == 2 || job->message_code == 3) &&
        job->ctrl && guest_server_ctrl_off >= 0) {
        struct guest_fiber *recipient = find_guest_task(
            (unsigned char *)job->ctrl - guest_server_ctrl_off);
        if (recipient && !strcmp((const char *)((unsigned char *)recipient->words +
                                                guest_name_off), "X-Caliber")) {
            guest_xcal_key_deletes++;
            fprintf(stderr,
                    "xcal_guest_jobdel task=%ld type=%ld ch=%ld scan=0x%016lx current=%u\n",
                    (long)(recipient - guest_fibers), (long)job->message_code,
                    (long)job->aux1, (unsigned long)job->aux2, guest_current);
        }
    }
    guest_job_delete(job);
    return 0;
}
static void guest_jobs_clear(struct guest_fiber *f) {
    for (unsigned done = 0; done < 2; done++) {
        struct guest_job *head = done ? guest_done_head(f) : guest_job_head(f);
        while (head->next != head) {
            struct guest_job *job = head->next;
            guest_job_unlink(job);
            guest_job_delete(job);
        }
    }
}
static struct guest_job *guest_job_find(void *request) {
    /* JobsHandler unlinks a job before invoking it. A task that yields while
     * executing its source or callback leaves that request in flight. */
    for (unsigned i = 0; i < GUEST_TASKS; i++) {
        if (guest_fibers[i].state != GUEST_RUNNABLE)
            continue;
        for (struct guest_active_job *active = guest_fibers[i].active_jobs;
             request && active; active = active->previous)
            if (active->job == request)
                return request;
        for (unsigned done = 0; done < 2; done++) {
            struct guest_job *head = done ? guest_done_head(&guest_fibers[i])
                                          : guest_job_head(&guest_fibers[i]);
            for (struct guest_job *job = head->next; job != head; job = job->next)
                if (job == request)
                    return job;
        }
    }
    return NULL;
}
static int wait_ready(struct guest_fiber *f) {
    /* A queued Break is delivered on the task's existing Yield return path.
     * It must be runnable even if it was sleeping or waiting for a message. */
    if (f->break_pending)
        return 1;
    if (f->wait_kind == GUEST_WAIT_NONE)
        return 1;
    if (f->wait_kind == GUEST_WAIT_TIMER)
        return (int64_t)(counter_now() - f->wait_deadline) >= 0;
    if (f->wait_kind == GUEST_WAIT_KEY) {
        /* KeyGet sleeps the focused task until a key message arrives. Keep
         * the readiness check non-consuming; host_key_scan owns dequeue and
         * applies the stock key-description filtering rules. */
        struct guest_fiber *server = f;
        for (unsigned hops = 0; server && hops < GUEST_TASKS; hops++) {
            struct guest_job *head = guest_job_head(server);
            for (struct guest_job *job = head->next; job != head;
                 job = job->next) {
                if (job->job_code == GUEST_JOBT_MESSAGE &&
                    (job->message_code == 2 || job->message_code == 3))
                    return 1;
            }
            server = guest_popup_parent(server);
        }
        return 0;
    }
    if (f->wait_kind == GUEST_WAIT_MESSAGE_TIMEOUT) {
        void *target = *(void **)f->wait_slot;
        struct guest_fiber *server = find_guest_task(target);
        if (!valid_guest_task(target))
            return 1;
        for (unsigned hops = 0; server && hops < GUEST_TASKS; hops++) {
            struct guest_job *head = guest_job_head(server);
            if (head->next != head)
                return 1;
            server = guest_popup_parent(server);
        }
        return (int64_t)(counter_now() - f->wait_deadline) >= 0;
    }
    if (f->wait_kind == GUEST_WAIT_JOB) {
        if (!f->wait_target) {
            struct guest_job *head = guest_done_head(f);
            return head->next != head;
        }
        struct guest_job *job = guest_job_find(f->wait_target);
        return !job || !!(job->flags & GUEST_JOBF_DONE);
    }
    void *target = *(void **)f->wait_slot;
    int valid = valid_guest_task(target);
    if (f->wait_kind == GUEST_WAIT_DEATH)
        return !valid;
    if (f->wait_kind == GUEST_WAIT_MESSAGE) {
        struct guest_fiber *server = find_guest_task(target);
        if (!valid)
            return 1;
        for (unsigned hops = 0; server && hops < GUEST_TASKS; hops++) {
            struct guest_job *head = guest_job_head(server);
            if (head->next != head)
                return 1;
            server = guest_popup_parent(server);
        }
        return 0;
    }
    if (f->wait_kind == GUEST_WAIT_SERVER) {
        struct guest_fiber *server = find_guest_task(target);
        return !valid || guest_job_head(server)->next != guest_job_head(server);
    }
    if (f->wait_kind == GUEST_WAIT_IDLE ||
        f->wait_kind == GUEST_WAIT_IDLE_TIMEOUT) {
        if (f->wait_kind == GUEST_WAIT_IDLE_TIMEOUT &&
            (int64_t)(counter_now() - f->wait_deadline) >= 0)
            return 1;
        if (!valid)
            return 1;
        void *filter = *(void **)((unsigned char *)target + guest_input_filter_off);
        struct guest_fiber *input = find_guest_task(filter);
        if (filter == f->words || !input || !valid_guest_task(filter))
            return 1;
        unsigned char *ctrl = (unsigned char *)filter + guest_server_ctrl_off;
        int linked = *(void **)ctrl == ctrl;
        int idle = !!(*guest_flags(input) & GUEST_IDLE);
        int prompt = !!(*guest_flags(input) & GUEST_CMD_LINE_PROMPT);
        int ready = linked && idle && (!f->wait_number || prompt);
        if (stock_startos_probe_trace) {
            uint64_t sample = ++stock_startos_idle_predicate_count;
            if (sample <= 16 || sample % 1000000 == 0) {
                char breadcrumb[256];
                snprintf(breadcrumb, sizeof(breadcrumb),
                         "stock-startos: idle-predicate sample=%llu caller=%u target=%u filter=%u linked=%d idle=%d prompt=%d require_prompt=%lld ready=%d target_flags=%08x input_flags=%08x\n",
                         (unsigned long long)sample, guest_current,
                         (unsigned)(find_guest_task(target) - guest_fibers),
                         (unsigned)(input - guest_fibers), linked, idle,
                         prompt, (long long)f->wait_number, ready,
                         *guest_flags(find_guest_task(target)),
                         *guest_flags(input));
                zc_output(breadcrumb);
            }
        }
        return ready;
    }
    return valid && *(int64_t *)((unsigned char *)target + guest_number_off) != f->wait_number;
}
static int guest_timer_pending(void) {
    for (unsigned i = 0; i < GUEST_TASKS; i++)
        if (guest_fibers[i].state == GUEST_RUNNABLE &&
            (guest_fibers[i].wait_kind == GUEST_WAIT_TIMER ||
             guest_fibers[i].wait_kind == GUEST_WAIT_IDLE_TIMEOUT ||
             guest_fibers[i].wait_kind == GUEST_WAIT_MESSAGE_TIMEOUT) &&
            !(*guest_flags(&guest_fibers[i]) & GUEST_SUSPENDED))
            return 1;
    return 0;
}
static unsigned next_guest(unsigned from) {
    for (unsigned step = 1; step <= GUEST_TASKS; step++) {
        unsigned i = (from + step) % GUEST_TASKS;
        if (guest_fibers[i].state == GUEST_RUNNABLE &&
            !(guest_fibers[i].kill_requested &&
              guest_fibers[i].words == guest_task_being_screen_updated) &&
            (guest_fibers[i].kill_requested ||
             (!(*guest_flags(&guest_fibers[i]) & GUEST_SUSPENDED) &&
              wait_ready(&guest_fibers[i]))))
            return i;
    }
    return 0; /* The root remains runnable while the shell is executing. */
}
static void enter_guest(unsigned next) __attribute__((noreturn));
static void enter_guest(unsigned next) {
    if (next != guest_current) {
        struct guest_fiber *cur = &guest_fibers[guest_current];
        struct guest_fiber *nxt = &guest_fibers[next];
        cur->irq_flags_live = (uint64_t)host_rflags_get(NULL);
        int64_t restore = (int64_t)nxt->irq_flags_live;
        host_rflags_set(&restore);
    }
    guest_current = next;
    Fs = next ? &guest_fibers[next].compiler_task : &task;
    set_guest_task(guest_fibers[next].words);
    longjmp(guest_fibers[next].context, 1);
}
static CHeapCtrl *code_owner(void *p) {
    uintptr_t address = (uintptr_t)p;
    for (struct block *b = arenas[1]; b; b = b->next) {
        uintptr_t start = (uintptr_t)(b + 1);
        if (b->used && address >= start && address - start < b->requested)
            return b->owner;
    }
    return NULL;
}
static int code_owner_is_live_task(CHeapCtrl *owner) {
    if (!owner)
        return 0;
    for (unsigned i = 1; i < GUEST_APP_TASKS; i++)
        if (guest_fibers[i].state == GUEST_RUNNABLE &&
            owner == &guest_fibers[i].compiler_code_heap)
            return 1;
    return 0;
}
static int code_lives_with_parent(void *entry, void *parent) {
    CHeapCtrl *owner = code_owner(entry);
    if (owner == &code_heap)
        return 1;
    for (unsigned hop = 0; hop < GUEST_TASKS && parent; hop++) {
        struct guest_fiber *f = find_guest_task(parent);
        if (!f)
            break;
        if (owner == &f->compiler_code_heap)
            return 1;
        parent = *(void **)((unsigned char *)f->words + guest_parent_off);
    }
    return 0;
}
static void *guest_child_head(void *parent) {
    return (unsigned char *)parent + guest_next_child_off - guest_next_sibling_off;
}
static int valid_child_link(void *link, void *head, void *parent) {
    if (link == head)
        return 1;
    struct guest_fiber *child = find_guest_task(link);
    return child && *(void **)((unsigned char *)child->words + guest_parent_off) == parent;
}
static void guest_trampoline(void) __attribute__((noreturn));
static void init_guest_fiber(unsigned i, void *parent, const char *name) {
    struct guest_fiber *f = &guest_fibers[i];
    unsigned char *words = (unsigned char *)f->words;
    unsigned char *heap = (unsigned char *)f->heap_words;
    f->state = GUEST_RUNNABLE;
    *(void **)words = words;
    memcpy(words + 8, "TskS", 4);
    *(void **)(words + guest_next_task_off) = words;
    *(void **)(words + guest_last_task_off) = words;
    *(void **)(words + guest_next_sibling_off) = words;
    *(void **)(words + guest_last_sibling_off) = words;
    /* KTask.ZC uses a synthetic CTask whose sibling links overlap these
     * two child-head fields. Preserve that exact sentinel representation. */
    void *child_head = guest_child_head(words);
    *(void **)(words + guest_next_child_off) = child_head;
    *(void **)(words + guest_last_child_off) = child_head;
    *(void **)(words + guest_next_ctrl_off) = words + guest_next_ctrl_off;
    *(void **)(words + guest_last_ctrl_off) = words + guest_next_ctrl_off;
    *(void **)(words + guest_next_cc_off) = words + guest_next_cc_off;
    *(void **)(words + guest_last_cc_off) = words + guest_next_cc_off;
    *(void **)(words + guest_parent_off) = parent;
    const char *dir = parent
        ? *(char **)((unsigned char *)parent + guest_cur_dir_off) : NULL;
    *(char **)(words + guest_cur_dir_off) =
        __AIWNIOS_StrDup((char *)(dir ? dir : "/"), &f->heap_owner);
    if (parent && guest_gs_off >= 0)
        *(void **)(words + guest_gs_off) =
            *(void **)((unsigned char *)parent + guest_gs_off);
    *(void **)(words + guest_input_filter_off) = words;
    *(void **)(words + guest_next_filter_off) = words;
    *(void **)(words + guest_next_ode_off) = words + guest_next_ode_off;
    *(void **)(words + guest_last_ode_off) = words + guest_next_ode_off;
    *(uint32_t *)(words + guest_display_flags_off) = parent
        ? *(uint32_t *)((unsigned char *)parent + guest_display_flags_off)
        : (1u << 1); /* DISPLAYf_NOT_RAW */
    uint64_t cols = zeal_fb_text_cols(), rows = zeal_fb_text_rows();
    if (!cols || cols > 512) cols = 100;
    if (!rows || rows > 512) rows = 75;
    *(int64_t *)(words + guest_win_left_off) = 0;
    *(int64_t *)(words + guest_win_right_off) = (int64_t)cols - 1;
    *(int64_t *)(words + guest_win_top_off) = 0;
    *(int64_t *)(words + guest_win_bottom_off) = (int64_t)rows - 1;
    *(uint8_t *)(words + guest_text_attr_off) = 0x0f;
    zeal_fb_task_text_reset(i);
    unsigned char *ctrl = words + guest_server_ctrl_off;
    *(void **)(ctrl + 0) = ctrl;
    *(void **)(ctrl + 8) = ctrl;
    *(void **)(ctrl + 16) = ctrl + 16;
    *(void **)(ctrl + 24) = ctrl + 16;
    *(int64_t *)(words + guest_number_off) = i ? (int64_t)++guest_task_serial : 0;
    *(void **)(words + guest_data_heap_off) = heap;
    /* Guest data and code allocations share a task heap owner only on the
     * data side. Preserve the separate code-pool handle so Fs->code_heap
     * allocations are charged to the code arena and reclaimed with this
     * fiber's compiler code heap. */
    *(void **)(words + guest_code_heap_off) = f->code_heap_words;
    memcpy((unsigned char *)f->code_heap_words + guest_heap_sig_off, "HcSV", 4);
    *(void **)((unsigned char *)f->code_heap_words + guest_heap_task_off) = words;
    sync_guest_heap(i ? &f->compiler_code_heap : &code_heap);
    /* Guest DEFINE/FramePtr tables are separate from the Aiwnios compiler
     * hash. Inherit the parent's definitions just as compiler names do;
     * DolDoc callbacks need the root's ST_DOC_CMDS and related lists.
     * HashTableNew's CHash/CHashTable layout matches ZealOS. */
    CHashTable *guest_hash = HashTableNew(1024, &f->heap_owner);
    if (parent)
        guest_hash->next = *(CHashTable **)((unsigned char *)parent +
                                           guest_hash_table_off);
    *(void **)(words + guest_hash_table_off) = guest_hash;
    memcpy(heap + guest_heap_sig_off, "HcSV", 4);
    *(void **)(heap + guest_heap_task_off) = words;
    f->irq_flags_live = 1u << 9; /* IF enabled until CLI/RFlagsSet. */
    if (i) {
        struct guest_fiber *parent_fiber = parent ? find_guest_task(parent) : NULL;
        CTask *parent_compiler = parent_fiber && parent_fiber != &guest_fibers[0]
            ? &parent_fiber->compiler_task : &task;
        f->compiler_task.heap = HeapCtrlInit(&f->compiler_heap, &f->compiler_task, 0);
        f->compiler_task.code_heap = HeapCtrlInit(&f->compiler_code_heap,
                                                  &f->compiler_task, 1);
        f->compiler_task.hash_table = HashTableNew(1024, &f->compiler_heap);
        f->compiler_task.hash_table->next = parent_compiler->hash_table;
    }
    if (name) {
        unsigned char *dst = words + guest_name_off;
        for (unsigned j = 0; j < 31 && name[j]; j++)
            dst[j] = (unsigned char)name[j];
        memcpy(words + guest_title_off, dst, 32);
        *(words + guest_title_src_off) = 2; /* TTS_TASK_NAME */
    }
}
static void init_guest_context(struct guest_fiber *f) {
    /* longjmp restores the saved x28 after enter_guest sets guest TLS. */
    f->context[9] = (uintptr_t)f->words; /* saved x28 (guest Fs) */
    f->context[11] = (uintptr_t)guest_trampoline; /* saved x30 */
    unsigned char *stack = f->large_stack ? f->large_stack : f->stack;
    size_t stack_size = f->large_stack ? f->stack_size : sizeof(f->stack);
    f->context[12] = (uintptr_t)(stack + stack_size); /* saved SP */
    __asm__ volatile("mrs %0, fpcr" : "=r"(f->context[22]));
    __asm__ volatile("mrs %0, fpsr" : "=r"(f->context[23]));
}
static struct guest_fiber *new_guest_fiber(void *entry, void *data, void *parent,
                                           const char *name, enum guest_entry kind,
                                           size_t stack_size) {
    if (!guest_task_bound ||
        !find_guest_task(parent) ||
        (kind != GUEST_ENTRY_INPUT_FILTER && !code_lives_with_parent(entry, parent)))
        return NULL;
    /* The saved AArch64 SP must remain 16-byte aligned even when a caller
     * requests a byte count that is not itself aligned. */
    if (stack_size > SIZE_MAX - 15)
        return NULL;
    stack_size = (stack_size + 15) & ~(size_t)15;
    unsigned first = kind == GUEST_ENTRY_SYSTEM ? GUEST_SYSTEM : 1;
    unsigned end = kind == GUEST_ENTRY_SYSTEM ? GUEST_SYSTEM + 1 : GUEST_APP_TASKS;
    for (unsigned i = first; i < end; i++) {
        struct guest_fiber *f = &guest_fibers[i];
        if (f->state == GUEST_RUNNABLE)
            continue;
        /* A finished fiber cannot release its own stack while executing on
         * it. Slot reuse runs on another fiber, so this is a safe point. */
        if (f->large_stack)
            __AIWNIOS_Free(f->large_stack);
        memset(f, 0, sizeof(*f));
        if (stack_size > GUEST_STACK_BYTES) {
            f->large_stack = __AIWNIOS_MAlloc((int64_t)stack_size,
                                               &guest_stack_heap);
            f->stack_size = stack_size;
        }
        f->entry = entry;
        f->data = data;
        f->entry_kind = kind;
        init_guest_fiber(i, parent, name);
        void *root = guest_fibers[0].words;
        void *tail = *(void **)((unsigned char *)root + guest_last_task_off);
        *(void **)((unsigned char *)f->words + guest_next_task_off) = root;
        *(void **)((unsigned char *)f->words + guest_last_task_off) = tail;
        *(void **)((unsigned char *)tail + guest_next_task_off) = f->words;
        *(void **)((unsigned char *)root + guest_last_task_off) = f->words;
        /* Match Sched.ZC TaskQueueInsChild: insert before the oldest child,
         * with the parent's embedded synthetic sibling as the ring head. */
        void *head = guest_child_head(parent);
        void *pred = *(void **)((unsigned char *)parent + guest_last_child_off);
        if (!valid_child_link(pred, head, parent))
            zc_fail("guest child ring corrupted");
        void *last = *(void **)((unsigned char *)pred + guest_last_sibling_off);
        if (!valid_child_link(last, head, parent) ||
            *(void **)((unsigned char *)last + guest_next_sibling_off) != pred)
            zc_fail("guest child ring corrupted");
        *(void **)((unsigned char *)last + guest_next_sibling_off) = f->words;
        *(void **)((unsigned char *)pred + guest_last_sibling_off) = f->words;
        *(void **)((unsigned char *)f->words + guest_last_sibling_off) = last;
        *(void **)((unsigned char *)f->words + guest_next_sibling_off) = pred;
        init_guest_context(f);
        return f;
    }
    return NULL;
}
static struct guest_fiber *ensure_guest_executive(void) {
    struct guest_fiber *f = &guest_fibers[GUEST_EXECUTIVE];
    if (f->state == GUEST_RUNNABLE)
        return f;
    memset(f, 0, sizeof(*f));
    f->entry_kind = GUEST_ENTRY_EXECUTIVE;
    init_guest_fiber(GUEST_EXECUTIVE, guest_fibers[0].words, "Executive");
    init_guest_context(f);
    return f;
}
static int64_t host_system_task_start(int64_t *a) {
    if (!guest_task_bound || guest_current || guest_task_exe_active ||
        guest_task_frame_active || code_owner((void *)(uintptr_t)a[0]) != &code_heap)
        return 0;
    struct guest_fiber *f = &guest_fibers[GUEST_SYSTEM];
    if (f->state == GUEST_RUNNABLE)
        return 42;
    CHashGlblVar *system = (CHashGlblVar *)HashFind("sys_task", task.hash_table,
                                                   HTT_GLBL_VAR, 1);
    if (!system || !system->data_addr)
        return 0;
    f = new_guest_fiber((void *)(uintptr_t)a[0], NULL, guest_fibers[0].words,
                       "System", GUEST_ENTRY_SYSTEM, GUEST_STACK_BYTES);
    if (!f)
        return 0;
    /* The bootstrap root already owns the kernel/global namespace inherited
     * by running tasks. System shares that persistent namespace and compiler
     * arenas, rather than creating a child-local table invisible to siblings.
     * Its guest heap, compiler context stack, queues and execution stack are
     * separate. The system task cannot exit or be killed during this session. */
    free(f->compiler_task.hash_table->body);
    free(f->compiler_task.hash_table);
    f->compiler_task.hash_table = task.hash_table;
    f->compiler_task.heap = &data_heap;
    f->compiler_task.code_heap = &code_heap;
    CHashTable **mirror = (CHashTable **)((unsigned char *)f->words + guest_hash_table_off);
    free((*mirror)->body);
    free(*mirror);
    *mirror = *(CHashTable **)((unsigned char *)guest_fibers[0].words + guest_hash_table_off);
    *(uint32_t *)((unsigned char *)f->words + guest_win_inhibit_off) = UINT32_MAX;
    *(uint32_t *)((unsigned char *)f->words + guest_display_flags_off) &= ~(1u << 0);
    *(void **)system->data_addr = f->words;
    return 42;
}
static void reclaim_guest_heap(CHeapCtrl *owner) {
    for (unsigned a = 0; a < 2; a++)
        for (struct block *b = arenas[a]; b;)
            b = (b->used && b->owner == owner) ? release(b)->next : b->next;
}
static int guest_has_children(struct guest_fiber *parent) {
    for (unsigned i = 1; i < GUEST_TASKS; i++)
        if (guest_fibers[i].state == GUEST_RUNNABLE &&
            *(void **)((unsigned char *)guest_fibers[i].words + guest_parent_off) == parent->words)
            return 1;
    return 0;
}
static struct guest_fiber *guest_job_waiter(struct guest_job *job) {
    struct guest_fiber *master = find_guest_task(job->master_task);
    if (master)
        return master;
    for (unsigned i = 0; i < GUEST_TASKS; i++)
        if (guest_fibers[i].state == GUEST_RUNNABLE &&
            guest_fibers[i].wait_kind == GUEST_WAIT_JOB &&
            guest_fibers[i].wait_target == job)
            return &guest_fibers[i];
    return NULL;
}
static void cancel_active_job(struct guest_job *job) {
    struct guest_fiber *master = find_guest_task(job->master_task);
    if (master && (job->flags & GUEST_JOBF_FOCUS_MASTER) &&
        !(*(uint32_t *)((unsigned char *)master->words + guest_win_inhibit_off) & 1u)) {
        struct guest_fiber *old_focus = find_guest_task(guest_focus_task);
        if (guest_focus_task != master->words) {
            fprintf(stderr, "guest_focus_mutation site=JobCancel old=%s/%ld new=%s/%ld flags=0x%08x\n",
                old_focus ? (const char *)((unsigned char *)old_focus->words + guest_name_off) : "none",
                old_focus ? (long)(old_focus - guest_fibers) : -1L,
                (const char *)((unsigned char *)master->words + guest_name_off),
                (long)(master - guest_fibers), job->flags);
        }
        guest_focus_cancel_restores++;
        guest_focus_cancel_master = master - guest_fibers;
        guest_focus_task = master->words;
    }
    struct guest_fiber *recipient = guest_job_waiter(job);
    if (job->job_code != GUEST_JOBT_EXE_STR ||
        (job->flags & GUEST_JOBF_FREE_ON_COMPLETE) || !recipient) {
        guest_job_delete(job);
        return;
    }
    /* An exiting server cannot finish its source expression. Publish a
     * canceled zero result so an existing JobResGet waiter can progress. */
    job->res = 0;
    job->flags |= GUEST_JOBF_DONE;
    job->ctrl = (unsigned char *)recipient->words + guest_server_ctrl_off;
    guest_job_insert(guest_done_head(recipient), job);
}
static void user_compilers_clear(struct guest_fiber *f);
static void finish_guest(unsigned i, int64_t result) {
    struct guest_fiber *f = &guest_fibers[i];
    if (f->state != GUEST_RUNNABLE)
        return;
    guest_mesh_forget_task(f->words);
    if (guest_has_children(f))
        zc_fail("task ended before its children");
    struct guest_fiber *popup_parent = guest_popup_parent(f);
    if (popup_parent)
        *(void **)((unsigned char *)popup_parent->words + guest_popup_off) = NULL;
    if (i != GUEST_EXECUTIVE) {
        void *parent = *(void **)((unsigned char *)f->words + guest_parent_off);
        if (!valid_guest_task(parent))
            zc_fail("guest task parent vanished");
        void *head = guest_child_head(parent);
        void *sibling_prev = *(void **)((unsigned char *)f->words + guest_last_sibling_off);
        void *sibling_next = *(void **)((unsigned char *)f->words + guest_next_sibling_off);
        if (!valid_child_link(sibling_prev, head, parent) ||
            !valid_child_link(sibling_next, head, parent) ||
            *(void **)((unsigned char *)sibling_prev + guest_next_sibling_off) != f->words ||
            *(void **)((unsigned char *)sibling_next + guest_last_sibling_off) != f->words)
            zc_fail("guest child ring corrupted");
        *(void **)((unsigned char *)sibling_prev + guest_next_sibling_off) = sibling_next;
        *(void **)((unsigned char *)sibling_next + guest_last_sibling_off) = sibling_prev;
        *(void **)((unsigned char *)f->words + guest_next_sibling_off) = f->words;
        *(void **)((unsigned char *)f->words + guest_last_sibling_off) = f->words;
        void *previous = *(void **)((unsigned char *)f->words + guest_last_task_off);
        void *next = *(void **)((unsigned char *)f->words + guest_next_task_off);
        if (!valid_guest_task(previous) || !valid_guest_task(next) ||
            *(void **)((unsigned char *)previous + guest_next_task_off) != f->words ||
            *(void **)((unsigned char *)next + guest_last_task_off) != f->words)
            zc_fail("guest task ring corrupted");
        *(void **)((unsigned char *)previous + guest_next_task_off) = next;
        *(void **)((unsigned char *)next + guest_last_task_off) = previous;
        *(void **)((unsigned char *)f->words + guest_next_task_off) = f->words;
        *(void **)((unsigned char *)f->words + guest_last_task_off) = f->words;
    }
    f->state = GUEST_DONE;
    if (guest_focus_task == f->words)
        guest_focus_task = NULL;
    if (f->entry_kind == GUEST_ENTRY_INPUT_FILTER) {
        void *parent_task = *(void **)((unsigned char *)f->words + guest_parent_off);
        struct guest_fiber *parent = find_guest_task(parent_task);
        if (parent) {
            /* The bootstrap supports one filter per server. Preserve keys
             * that arrived behind its text jobs when the filter exits. */
            struct guest_job *head = guest_job_head(f);
            for (struct guest_job *job = head->next, *next; job != head; job = next) {
                next = job->next;
                if (job->job_code == GUEST_JOBT_MESSAGE) {
                    guest_job_unlink(job);
                    job->ctrl = (unsigned char *)parent->words + guest_server_ctrl_off;
                    guest_job_insert(guest_job_head(parent), job);
                    *guest_flags(parent) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
                }
            }
            *(void **)((unsigned char *)parent->words + guest_input_filter_off) = parent->words;
            *(void **)((unsigned char *)parent->words + guest_next_filter_off) = parent->words;
            *guest_flags(parent) &= ~GUEST_FILTER_INPUT;
        }
    }
    f->result = result;
    for (struct guest_active_job *active = f->active_jobs; active;
         active = active->previous)
        cancel_active_job(active->job);
    f->active_jobs = NULL;
    f->except_top = f->except_caught = NULL;
    f->unwind = NULL;
    guest_jobs_clear(f);
    user_compilers_clear(f);
    reclaim_guest_heap(&f->heap_owner);
    if (i) {
        reclaim_guest_heap(&f->compiler_code_heap);
        reclaim_guest_heap(&f->compiler_heap);
        f->compiler_task.hash_table = NULL;
    }
    memset((unsigned char *)f->words + 8, 0, 4); /* no longer a valid CTask */
    guest_completed++;
}
static void end_guest_current(int64_t result) __attribute__((noreturn));
static int64_t host_task_yield(int64_t *a);
static void wait_for_screen_update(struct guest_fiber *f) {
    while (f->words == guest_task_being_screen_updated) {
        f->kill_requested = 1;
        *guest_flags(f) |= GUEST_KILL_TASK;
        (void)host_task_yield(NULL);
    }
}
static void end_guest_current(int64_t result) {
    unsigned me = guest_current;
    struct guest_fiber *f = &guest_fibers[me];
    if (!me || me == GUEST_EXECUTIVE || me == GUEST_SYSTEM || f->state != GUEST_RUNNABLE)
        zc_fail("cannot end root, executive or system task");
    /* Pinned TaskEnd leaves a task alive while GrUpdateTaskWin/ODEs still
     * hold references to its window and documents. Retry only after that
     * drawing pass has released the task. */
    wait_for_screen_update(f);
    if (f->ending) {
        guest_unwind_all();
        longjmp(f->end_context, 1); /* Exit inside a callback resumes teardown. */
    }
    f->ending = 1;
    f->kill_requested = 0;
    f->wait_kind = GUEST_WAIT_NONE;
    *guest_flags(f) &= ~(GUEST_KILL_TASK | GUEST_SUSPENDED | GUEST_AWAITING_MESSAGE);
    guest_unwind_all();
    (void)setjmp(f->end_context);
    for (;;) {
        void **slot = (void **)((unsigned char *)f->words + guest_end_cb_off);
        void *callback = *slot;
        if (!callback)
            break;
        if (!code_lives_with_parent(callback, f->words))
            zc_fail("task end callback has no live code owner");
        *slot = NULL; /* An Exit inside the callback cannot invoke it twice. */
        (void)FFI_CALL_TOS_0(callback);
    }
    while (guest_has_children(f)) {
        for (unsigned child = 1; child < GUEST_TASKS; child++) {
            struct guest_fiber *dependent = &guest_fibers[child];
            if (dependent->state == GUEST_RUNNABLE &&
                *(void **)((unsigned char *)dependent->words + guest_parent_off) == f->words &&
                !dependent->ending) {
                dependent->kill_requested = 1;
                *guest_flags(dependent) |= GUEST_KILL_TASK;
            }
        }
        (void)host_task_yield(NULL);
    }
    /* An end callback or child cleanup may have yielded to a new frame. */
    wait_for_screen_update(f);
    finish_guest(me, result);
    enter_guest(next_guest(me));
}
static void guest_trampoline(void) {
    unsigned me = guest_current;
    guest_fibers[me].started = 1;
    if (guest_fibers[me].entry_kind == GUEST_ENTRY_EXECUTIVE)
        guest_executive_loop();
    if (guest_fibers[me].kill_requested)
        end_guest_current(-1);
    if (guest_fibers[me].entry_kind == GUEST_ENTRY_INPUT_FILTER) {
        guest_input_filter_loop();
        end_guest_current(0);
    }
    int64_t result = guest_fibers[me].entry_kind == GUEST_ENTRY_SPAWN
                         ? FFI_CALL_TOS_1(guest_fibers[me].entry,
                                          (int64_t)(uintptr_t)guest_fibers[me].data)
                         : FFI_CALL_TOS_0(guest_fibers[me].entry);
    end_guest_current(result);
}
static int64_t host_task_spawn(int64_t *a) {
    struct guest_fiber *f = new_guest_fiber((void *)(uintptr_t)a[0], NULL,
                                            guest_fibers[guest_current].words, NULL,
                                            GUEST_ENTRY_NO_ARG,
                                            GUEST_STACK_BYTES);
    return f ? (int64_t)(f - guest_fibers) : -1;
}
static int64_t host_call_n_on_stack(int64_t *a) {
    uintptr_t stack_low = (uintptr_t)a[0];
    uintptr_t stack_top = (uintptr_t)a[1] & ~(uintptr_t)15;
    int64_t argc = a[3];
    int64_t *argv = (int64_t *)(uintptr_t)a[4];
    uint64_t spill_bytes;
    if (!stack_low || stack_top <= stack_low || !a[2] || argc < 0 || argc > 1024 ||
        (argc && !argv))
        return -1;
    spill_bytes = argc > 8 ? (uint64_t)(argc - 8) * 8 : 0;
    spill_bytes = (spill_bytes + 15) & ~UINT64_C(15);
    if (stack_top - stack_low < spill_bytes)
        return -1;
    struct guest_fiber *fiber = guest_task_bound ? &guest_fibers[guest_current] : NULL;
    struct guest_unwind *unwind_before = fiber ? fiber->unwind : NULL;
    int64_t result = TempleOS_CallNOnStack(stack_top, (void (*)(void))(uintptr_t)a[2],
                                           argc, argv);
    if (fiber && fiber->unwind != unwind_before)
        zc_fail("CallNOnStack changed native unwind scope order");
    return result;
}
static struct guest_fiber *find_guest_task(void *task) {
    for (unsigned i = 0; i < GUEST_TASKS; i++)
        if (guest_fibers[i].words == task && guest_fibers[i].state == GUEST_RUNNABLE)
            return &guest_fibers[i];
    return NULL;
}
static int64_t host_cd(int64_t *a) {
    const char *requested = (const char *)(uintptr_t)a[0];
    char path[134];
    if (stock_startos_probe_trace)
        zc_output("stock-startos: entered host Cd\n");
    if (!guest_task_bound)
        return 0;
    if (requested && !*requested)
        return 1;
    /* Cd(NULL) selects home, as in DiskDirB. Directory creation is still
     * unavailable; missing paths fail without changing the current dir. */
    if (guest_path(requested ? requested : "~", path))
        return 0;
    const char *dir = path;
    if ((!strncmp(path, "ram:", 4) && !zc_ram_dir_exists(path)) ||
        (strncmp(path, "ram:", 4) &&
         !source_dir_exists(path + (!strncmp(path, "disk:", 5) ? 5 : 0))))
        return 0;
    struct guest_fiber *f = &guest_fibers[guest_current];
    char **current = (char **)((unsigned char *)f->words + guest_cur_dir_off);
    char *next = __AIWNIOS_StrDup((char *)dir, &f->heap_owner);
    free(*current);
    *current = next;
    return 1;
}
static int64_t host_dir_cur(int64_t *a) {
    struct guest_fiber *task = a[0] ? find_guest_task((void *)(uintptr_t)a[0])
        : guest_task_bound ? &guest_fibers[guest_current] : NULL;
    struct guest_fiber *owner = a[1] ? find_guest_task((void *)(uintptr_t)a[1])
        : guest_task_bound ? &guest_fibers[guest_current] : NULL;
    if (!task || !owner)
        return 0;
    char *dir = *(char **)((unsigned char *)task->words + guest_cur_dir_off);
    return dir ? (int64_t)(uintptr_t)__AIWNIOS_StrDup(dir, &owner->heap_owner) : 0;
}
static int64_t host_sound(int64_t *a) {
    /* Preserve the stock ona note interface and drive the optional PCM device. */
    zc_virtio_sound_set_tone((int8_t)a[0]);
    if (guest_screencast_state && guest_screencast_layout.ready) {
        unsigned char *state = guest_screencast_state;
        int8_t ona = (int8_t)a[0];
        memcpy(state + guest_screencast_layout.ona_off, &ona, sizeof(ona));
        if (*(uint8_t *)(state + guest_screencast_layout.record_off)) {
            unsigned char *head = state + guest_screencast_layout.sound_head_off;
            void *next = NULL, *last = NULL;
            memcpy(&next, head + guest_screencast_layout.sound_next_off,
                   sizeof(next));
            memcpy(&last, head + guest_screencast_layout.sound_last_off,
                   sizeof(last));
            uintptr_t arena_start = (uintptr_t)data_arena;
            uintptr_t arena_end = arena_start + DATA_BYTES;
            if (!next || !last ||
                (next != head && ((uintptr_t)next < arena_start ||
                                  (uintptr_t)next >= arena_end)) ||
                (last != head && ((uintptr_t)last < arena_start ||
                                  (uintptr_t)last >= arena_end))) {
                next = last = head;
                memcpy(head + guest_screencast_layout.sound_next_off,
                       &next, sizeof(next));
                memcpy(head + guest_screencast_layout.sound_last_off,
                       &last, sizeof(last));
            }
            struct block *node_block = arena_alloc(
                (int64_t)guest_screencast_layout.sound_size, &data_heap,
                (uintptr_t)__builtin_return_address(0));
            unsigned char *node = (unsigned char *)node_block;
            memset(node, 0, guest_screencast_layout.sound_size);
            double seconds = (double)host_monotonic_ns(NULL) / 1000000000.0;
            memcpy(node + guest_screencast_layout.sound_next_off,
                   &head, sizeof(head));
            memcpy(node + guest_screencast_layout.sound_last_off,
                   &last, sizeof(last));
            memcpy(node + guest_screencast_layout.sound_tS_off,
                   &seconds, sizeof(seconds));
            memcpy(node + guest_screencast_layout.sound_ona_off,
                   &ona, sizeof(ona));
            memcpy((unsigned char *)last + guest_screencast_layout.sound_next_off,
                   &node, sizeof(node));
            memcpy(head + guest_screencast_layout.sound_last_off,
                   &node, sizeof(node));
            if (next == head)
                memcpy(head + guest_screencast_layout.sound_next_off,
                       &node, sizeof(node));
        }
    }
    return 0;
}
static double host_screencast_seconds(void) {
    return (double)host_monotonic_ns(NULL) / 1000000000.0;
}
static int64_t host_screencast_now(int64_t *a) {
    (void)a;
    /* CDate deltas in captured GR/AU records are relative to this call. A
     * zero epoch preserves monotonic elapsed-time naming without pretending
     * the compatibility guest has a wall-clock RTC. */
    return 0;
}
static int64_t host_screencast(int64_t *a) {
    if (!guest_screencast_state || !guest_screencast_layout.ready)
        zc_fail("ScreenCast state is not initialized");
    unsigned char *state = guest_screencast_state;
    uint8_t old = *(uint8_t *)(state + guest_screencast_layout.record_off) & 1;
    *(uint8_t *)(state + guest_screencast_layout.just_audio_off) = a[1] != 0;
    if (a[0]) {
        if (!old) {
            char *format = (char *)(uintptr_t)a[2];
            if (!format)
                format = "B:/Tmp/%X.GR";
            size_t length = strlen(format);
            if (length >= DATA_BYTES)
                zc_fail("ScreenCast print format is too large");
            char *copy = arena_alloc((int64_t)length + 1, &data_heap,
                                     (uintptr_t)__builtin_return_address(0));
            memcpy(copy, format, length + 1);
            char *prior = NULL;
            memcpy(&prior, state + guest_screencast_layout.print_format_off,
                   sizeof(prior));
            if (prior)
                __AIWNIOS_Free(prior);
            memcpy(state + guest_screencast_layout.print_format_off,
                   &copy, sizeof(copy));
            CHashFun *now = (CHashFun *)HashFind("ZcScreenCastNow",
                                                 Fs->hash_table, HTT_FUN, 1);
            if (!now || !now->fun_ptr ||
                (now->base.base.type & HTF_EXTERN))
                zc_fail("ScreenCast relative timestamp callback is unavailable");
            memcpy(state + guest_screencast_layout.t0_now_off,
                   &now->fun_ptr, sizeof(now->fun_ptr));
            double seconds = host_screencast_seconds();
            memcpy(state + guest_screencast_layout.t0_tS_off,
                   &seconds, sizeof(seconds));
            unsigned char *head = state + guest_screencast_layout.sound_head_off;
            void *next = head, *last = head;
            memcpy(head + guest_screencast_layout.sound_next_off,
                   &next, sizeof(next));
            memcpy(head + guest_screencast_layout.sound_last_off,
                   &last, sizeof(last));
            memcpy(head + guest_screencast_layout.sound_tS_off,
                   &seconds, sizeof(seconds));
            int8_t ona = *(int8_t *)(state + guest_screencast_layout.ona_off);
            memcpy(head + guest_screencast_layout.sound_ona_off,
                   &ona, sizeof(ona));
        }
        *(uint8_t *)(state + guest_screencast_layout.record_off) = 1;
    } else {
        *(uint8_t *)(state + guest_screencast_layout.record_off) = 0;
    }
    /* KMisc.ZC calls Sound after changing recording state. */
    int64_t sound_args[1] = {
        *(int8_t *)(state + guest_screencast_layout.ona_off)};
    host_sound(sound_args);
    return old;
}
static int64_t host_sound_max_pump_gap(int64_t *a) {
    (void)a;
    return (int64_t)zc_virtio_sound_max_pump_gap_us();
}
static int64_t host_sound_submitted_frames(int64_t *a) {
    (void)a;
    return (int64_t)zc_virtio_sound_submitted_frames();
}
static int64_t host_sound_timer_enable(int64_t *a) {
    (void)a;
    return zc_sound_timer_enable();
}
static int64_t host_sound_timer_irqs(int64_t *a) {
    (void)a;
    return (int64_t)zc_sound_timer_irq_count();
}
static int64_t host_sound_timer_total_irqs(int64_t *a) {
    (void)a;
    return (int64_t)zc_sound_timer_total_irq_count();
}
static int64_t host_vk_irq_count(int64_t *a) {
    (void)a;
    return (int64_t)zc_vk_irq_count();
}
static int64_t host_vk_irq_chords(int64_t *a) {
    (void)a;
    return (int64_t)zc_vk_irq_chords();
}
static int64_t host_sound_timer_enabled(int64_t *a) {
    (void)a;
    return zc_sound_timer_enabled();
}
static int64_t host_sound_current_hz(int64_t *a) {
    (void)a;
    return (int64_t)zc_sound_current_hz();
}
static int64_t host_sleep(int64_t *a);
static void host_beep_busy_wait(uint64_t milliseconds) {
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency)
        zc_fail("generic timer frequency unavailable");
    uint64_t seconds = milliseconds / 1000;
    if (seconds > (uint64_t)INT64_MAX / frequency)
        zc_fail("Beep duration too long");
    uint64_t ticks = seconds * frequency +
        (milliseconds % 1000) * frequency / 1000;
    if (ticks > (uint64_t)INT64_MAX)
        zc_fail("Beep duration too long");
    uint64_t deadline = counter_now() + ticks;
    uint64_t next_pump = counter_now();
    uint64_t pump_interval = frequency / 100;
    if (!pump_interval)
        pump_interval = 1;
    while ((int64_t)(counter_now() - deadline) < 0) {
        uint64_t now = counter_now();
        if ((int64_t)(now - next_pump) >= 0) {
            zc_virtio_sound_pump();
            next_pump = now + pump_interval;
        }
        __asm__ volatile("yield");
    }
}
static void host_beep_wait(uint64_t milliseconds, int busy) {
    /* Sleep's compiler-dispatch path cannot yield and therefore cannot pump
     * device queues. Service VirtIO audio explicitly in that context. */
    if (busy || guest_task_exe_active) {
        host_beep_busy_wait(milliseconds);
    } else {
        int64_t delay[1] = {(int64_t)milliseconds};
        (void)host_sleep(delay);
    }
}
static void host_beep_wait_tone(int busy) {
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency)
        zc_fail("generic timer frequency unavailable");
    uint64_t start = counter_now();
    uint64_t minimum = start + frequency / 2;
    uint64_t timeout = start + frequency * 2;
    uint64_t next_pump = start;
    uint64_t pump_interval = frequency / 100;
    if (!pump_interval)
        pump_interval = 1;
    while (!zc_virtio_sound_beep_done() ||
           (int64_t)(counter_now() - minimum) < 0) {
        uint64_t now = counter_now();
        if ((int64_t)(now - timeout) >= 0)
            break;
        /* Source compilation can't hand the scheduler away. Keep the device
         * queue moving explicitly in that path and in Beep(..., TRUE). */
        if (busy || guest_task_exe_active) {
            if ((int64_t)(now - next_pump) >= 0) {
                zc_virtio_sound_pump();
                next_pump = now + pump_interval;
            }
            __asm__ volatile("yield");
        } else {
            int64_t delay[1] = {5};
            (void)host_sleep(delay);
        }
    }
}
static int64_t host_beep(int64_t *a) {
    /* KMisc.ZC Beep emits 500 ms of tone, then waits 200 ms before returning.
     * Preserve its busy/non-busy wait choice while routing sound to VirtIO. */
    zc_virtio_sound_beep((int8_t)a[0]);
    host_beep_wait_tone(a[1] != 0);
    zc_virtio_sound_set_tone(0);
    host_beep_wait(200, a[1] != 0);
    return 0;
}
static int64_t host_sound_reset(int64_t *a) {
    (void)a;
    zc_virtio_sound_set_tone(0);
    return 0;
}
static double host_log2_positive(double x) {
    union { double f; uint64_t u; } value = { .f = x };
    int exponent;
    double mantissa, y, y2, term, sum;
    int i;
    if (!(x > 0.0) || (value.u & 0x7ff0000000000000ULL) ==
                          0x7ff0000000000000ULL)
        return 0.0;
    exponent = (int)((value.u >> 52) & 0x7ff) - 1023;
    if (((value.u >> 52) & 0x7ff) == 0) {
        x *= 4503599627370496.0;
        value.f = x;
        exponent = (int)((value.u >> 52) & 0x7ff) - 1023 - 52;
    }
    value.u = (value.u & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
    mantissa = value.f;
    y = (mantissa - 1.0) / (mantissa + 1.0);
    y2 = y * y;
    term = y;
    sum = term;
    for (i = 3; i <= 25; i += 2) {
        term *= y2;
        sum += term / i;
    }
    return exponent + (2.0 * sum) * 1.44269504088896340736;
}
static double host_exp2(double x) {
    union { double f; uint64_t u; } input = { .f = x * 0.69314718055994530942 };
    union { double f; uint64_t u; } output;
    output.u = hc_builtin_exp(input.u);
    return output.f;
}
static int64_t host_freq2ona(int64_t *a) {
    double frequency;
    memcpy(&frequency, &a[0], sizeof(frequency));
    if (!(frequency > 0.0))
        return 0;
    double semitone = 12.0 * host_log2_positive((32.0 / 440.0) * frequency);
    if (!(semitone > 1.0))
        return 1;
    if (semitone >= INT8_MAX)
        return INT8_MAX;
    return (int64_t)semitone;
}
static int64_t host_ona2freq(int64_t *a) {
    int8_t ona = (int8_t)a[0];
    double frequency = ona ? (440.0 / 32.0) * host_exp2(ona / 12.0) : 0.0;
    int64_t bits;
    memcpy(&bits, &frequency, sizeof(bits));
    return bits;
}
static int64_t host_fb_task_text_compose(int64_t *a) {
    struct guest_fiber *f = find_guest_task((void *)(uintptr_t)a[0]);
    uint32_t *plane = guest_text_plane(a[1], a[2], 75);
    if (!f || !plane || a[2] != 100)
        return 0;
    unsigned char *task = (unsigned char *)f->words;
    return (int64_t)zeal_fb_task_text_compose(
        (unsigned)(f - guest_fibers),
        *(int64_t *)(task + guest_win_left_off),
        *(int64_t *)(task + guest_win_right_off),
        *(int64_t *)(task + guest_win_top_off),
        *(int64_t *)(task + guest_win_bottom_off), plane, a[2],
        (const uint16_t *)(uintptr_t)a[3], (uint16_t)a[4]);
}
static int64_t host_fb_shell_text_compose(int64_t *a) {
    uint32_t *plane = guest_text_plane(a[0], a[1], 75);
    if (!plane || a[1] != 100)
        return 0;
    return (int64_t)zeal_fb_shell_text_compose(plane, a[1]);
}
static int focused_key_wait_pending(void) {
    struct guest_fiber *focus = find_guest_task(guest_focus_task);
    return key_reader && focus && focus->key_wait_active &&
           focus->wait_kind == GUEST_WAIT_KEY &&
           !(*guest_flags(focus) & GUEST_SUSPENDED);
}
static int valid_guest_task(void *task) {
    struct guest_fiber *f = find_guest_task(task);
    return f && *(void **)f->words == f->words &&
           !memcmp((unsigned char *)f->words + 8, "TskS", 4);
}
static int64_t host_task_focus_next(int64_t *a) {
    (void)a;
    /* Walk the application ring; the hidden System server inhibits focus.
     * The CPU executive is outside this ring. */
    void *root = guest_fibers[0].words;
    void *start = valid_guest_task(guest_focus_task) &&
                  guest_focus_task != guest_fibers[GUEST_EXECUTIVE].words
        ? guest_focus_task : root;
    struct guest_fiber *old_focus = find_guest_task(guest_focus_task);
    guest_focus_next_calls++;
    guest_focus_next_old = old_focus ? old_focus - guest_fibers : -1;
    guest_focus_next_new = -1;
    void *task = *(void **)((unsigned char *)start + guest_next_task_off);
    guest_focus_task = NULL;
    for (unsigned hops = 0; hops < GUEST_TASKS; hops++) {
        if (!valid_guest_task(task) || task == guest_fibers[GUEST_EXECUTIVE].words)
            zc_fail("guest task ring corrupted");
        if (!(*(uint32_t *)((unsigned char *)task + guest_win_inhibit_off) & 1u)) {
            guest_focus_task = task;
            guest_focus_next_new = find_guest_task(task) - guest_fibers;
            return 0;
        }
        if (task == start)
            break;
        task = *(void **)((unsigned char *)task + guest_next_task_off);
    }
    return 0;
}
static int64_t host_spawn(int64_t *a) {
    void *entry = (void *)(uintptr_t)a[0];
    /* Upstream Spawn defaults parent=NULL to the current task (Fs). Default
     * here to the calling guest task too, so nested apps can spawn their own
     * local worker functions without failing code-owner validation. */
    void *parent = a[4] ? (void *)(uintptr_t)a[4]
                        : guest_fibers[guest_current].words;
    /* UTM exposes one guest CPU, so explicit CPU 0 and the upstream default
     * (-1, any CPU) have identical scheduling semantics here. */
    if (!guest_task_bound || (a[3] != -1 && a[3] != 0) ||
        a[5] < 0 || (uint64_t)a[5] > GUEST_STACK_MAX_BYTES ||
        a[6] != (1 << 8) ||
        !find_guest_task(parent))
        return 0;
    size_t stack_size = a[5] ? (size_t)a[5] : GUEST_STACK_BYTES;
    if (stack_size < GUEST_STACK_BYTES)
        stack_size = GUEST_STACK_BYTES;
    struct guest_fiber *f = new_guest_fiber(entry, (void *)(uintptr_t)a[1], parent,
                                            (const char *)(uintptr_t)a[2], GUEST_ENTRY_SPAWN,
                                            stack_size);
    return (int64_t)(uintptr_t)(f ? f->words : NULL);
}
static int64_t host_task_validate(int64_t *a) {
    return valid_guest_task((void *)(uintptr_t)a[0]);
}
static int64_t host_is_suspended(int64_t *a) {
    void *task = a[0] ? (void *)(uintptr_t)a[0] : guest_fibers[guest_current].words;
    struct guest_fiber *f = find_guest_task(task);
    return f && !!(*guest_flags(f) & GUEST_SUSPENDED);
}
static int64_t host_suspend(int64_t *a) {
    void *task = a[0] ? (void *)(uintptr_t)a[0] : guest_fibers[guest_current].words;
    struct guest_fiber *f = find_guest_task(task);
    if (!f || f == &guest_fibers[0] || f == &guest_fibers[GUEST_SYSTEM])
        return 0; /* The shell and system server must remain schedulable. */
    uint32_t *flags = guest_flags(f);
    int64_t old = !!(*flags & GUEST_SUSPENDED);
    if (a[1])
        *flags |= GUEST_SUSPENDED;
    else
        *flags &= ~GUEST_SUSPENDED;
    return old;
}
static int64_t host_kill(int64_t *a) {
    struct guest_fiber *f = find_guest_task((void *)(uintptr_t)a[0]);
    if (!f || f == &guest_fibers[0] || f == &guest_fibers[GUEST_EXECUTIVE] ||
        f == &guest_fibers[GUEST_SYSTEM] || a[2])
        return 0; /* Protect the three session services. */
    unsigned i = (unsigned)(f - guest_fibers);
    if (dispatch_blocks_current()) {
        void *ancestor = guest_fibers[guest_current].words;
        for (unsigned hop = 0; hop < GUEST_TASKS && ancestor; hop++) {
            if (ancestor == f->words)
                zc_fail("kill current or ancestor during job dispatch is unsupported");
            struct guest_fiber *current = find_guest_task(ancestor);
            ancestor = current ? *(void **)((unsigned char *)current->words + guest_parent_off)
                               : NULL;
        }
    }
    if (f->ending)
        return 1; /* The callback already started; DeathWait waits for teardown. */
    int has_callback = !!*(void **)((unsigned char *)f->words + guest_end_cb_off);
    if (has_callback || guest_has_children(f) ||
        f->words == guest_task_being_screen_updated) {
        /* ExeFile/source jobs may yield while their compiled body runs.
         * Their parser flag is clear here, and child teardown must be able
         * to run callbacks (popup cleanup and application worker tasks).
         * Current/ancestor kills keep the stricter guard above. */
        if (guest_task_exe_active ||
            (guest_job_call_active && guest_current == GUEST_EXECUTIVE))
            zc_fail("kill with task teardown during job dispatch is unsupported");
        f->kill_requested = 1;
        *guest_flags(f) |= GUEST_KILL_TASK;
        if (i == guest_current)
            end_guest_current(-1);
        if (a[1])
            while (f->state == GUEST_RUNNABLE &&
                   (f->kill_requested || !has_callback))
                (void)host_task_yield(NULL);
        return 1;
    }
    finish_guest(i, -1);
    if (i == guest_current)
        enter_guest(next_guest(i));
    return 1; /* Termination is synchronous, so wait=TRUE is already met. */
}
static int64_t host_task_yield(int64_t *a) {
    (void)a;
    /* Keep queued PCM buffers filled while cooperative guest tasks yield. */
    zc_virtio_sound_pump();
    /* A frame can borrow root's identity while running on WinMgr's stack.
     * Saving a scheduler context here would replace root's suspended shell
     * context with that borrowed stack. Let DocRecalc's short lock deadline
     * advance and bail out; the owning task can finish after the frame. */
    if (guest_task_frame_active && guest_current == 0) {
        if (guest_focus_task)
            poll_guest_keys();
        (void)host_time_cal(NULL);
        return 0;
    }
    unsigned me = guest_current;
    struct guest_fiber *self = &guest_fibers[me];
    if (guest_task_exe_active)
        zc_fail("yield during job dispatch is unsupported");
    /* Root's fallback jobs remain available to module-only sessions. The
     * dedicated source server dispatches its ordinary work in ServerTaskCont;
     * a yielding system job admits only nested internal Sys requests. Never
     * enter the parser while it is compiling. */
    int serve_system = !me || (me == GUEST_SYSTEM &&
                              (self->source_job_active || self->active_jobs));
    uint32_t was_idle = *guest_flags(self) & GUEST_IDLE;
    int park_server = !me ? 0 : self->wait_kind == GUEST_WAIT_NONE &&
        (*guest_flags(self) & GUEST_AWAITING_MESSAGE) &&
        guest_job_head(self)->next == guest_job_head(self);
    if (serve_system) {
        int64_t handle[2] = {0, 0};
        (void)host_jobs_handler_mode(handle, self->source_job_active || self->active_jobs);
        // Only the module-only root fallback borrows IDLE while yielding.
        // A real server with an in-flight job must keep TaskWait blocked.
        if (!me)
            *guest_flags(self) |= GUEST_IDLE;
    }
    if (park_server) {
        self->wait_target = self->words;
        self->wait_slot = &self->wait_target;
        self->wait_kind = GUEST_WAIT_SERVER;
    }
    /* Only poll device input for the explicitly focused task. A merely
     * waiting background task must not steal serial-shell input. */
    if (guest_focus_task)
        poll_guest_keys();
    guest_process_ctrl_alt_break();
    unsigned next = next_guest(me);
    if (stock_startos_probe_trace &&
        stock_startos_scheduler_trace_count < 48) {
        struct guest_fiber *nf = &guest_fibers[next];
        char breadcrumb[256];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: scheduler yield=%u from=%u state=%u wait=%u flags=%08x jobs=%d source=%d to=%u state=%u wait=%u flags=%08x\n",
                 ++stock_startos_scheduler_trace_count, me, self->state,
                 self->wait_kind, *guest_flags(self), self->active_jobs != NULL,
                 self->source_job_active, next, nf->state, nf->wait_kind,
                 *guest_flags(nf));
        zc_output(breadcrumb);
    }
    if (stock_startos_probe_trace && self->wait_kind == GUEST_WAIT_IDLE) {
        uint64_t sample = ++stock_startos_wait_yield_trace_count;
        if (sample <= 12 || sample % 100000 == 0) {
            struct guest_fiber *target = find_guest_task(self->wait_target);
            struct guest_fiber *nf = &guest_fibers[next];
            char breadcrumb[320];
            snprintf(breadcrumb, sizeof(breadcrumb),
                     "stock-startos: idle-wait yield=%llu caller=%u flags=%08x target=%u flags=%08x state=%u started=%u next=%u wait=%u state=%u\n",
                     (unsigned long long)sample, me,
                     *guest_flags(self),
                     target ? (unsigned)(target - guest_fibers) : GUEST_TASKS,
                     target ? *guest_flags(target) : 0,
                     target ? target->state : GUEST_DONE,
                     target ? target->started : 0, next,
                     nf->wait_kind, nf->state);
            zc_output(breadcrumb);
        }
    }
    if (guest_xcal_yield_trace_budget) {
        struct guest_fiber *nf = &guest_fibers[next];
        fprintf(stderr,
                "xcal_yield from=%u/%s wait=%u state=%u to=%u/%s wait=%u state=%u frame=%u\n",
                me, (const char *)((unsigned char *)self->words + guest_name_off),
                self->wait_kind, self->state, next,
                (const char *)((unsigned char *)nf->words + guest_name_off),
                nf->wait_kind, nf->state, guest_task_frame_active);
        guest_xcal_yield_trace_budget--;
    }
    if (next != me) {
        int resumed = setjmp(self->context);
        if (!resumed)
            enter_guest(next);
        else if (stock_startos_probe_trace &&
                 stock_startos_scheduler_trace_count < 48) {
            char breadcrumb[160];
            if (me == 1)
                stock_startos_post_resume_trace = 1;
            snprintf(breadcrumb, sizeof(breadcrumb),
                     "stock-startos: scheduler resumed fiber=%u return=%d flags=%08x wait=%u\n",
                     me, resumed, *guest_flags(self), self->wait_kind);
            zc_output(breadcrumb);
        }
    }
    /* Device IRQ actions are queued until their focused cooperative task is
     * current. Never raise Break in the window-manager input poller. */
    if (self->break_pending) {
        self->break_pending = 0;
        host_guest_break_current_task();
    }
    /* A child can queue Sys work and suspend itself in the slice above.
     * Pump before returning to root's task-wait loop, which may otherwise
     * see no runnable child and stop before dispatching the request. */
    if (serve_system) {
        int64_t handle[2] = {0, 0};
        (void)host_jobs_handler_mode(handle, self->source_job_active || self->active_jobs);
        *guest_flags(self) = (*guest_flags(self) & ~GUEST_IDLE) | was_idle;
    }
    if (park_server)
        self->wait_kind = GUEST_WAIT_NONE;
    if (self->kill_requested && !self->ending &&
        self->words != guest_task_being_screen_updated)
        end_guest_current(-1);
    return 0;
}
static int64_t host_task_exit(int64_t *a) {
    (void)a;
    if (guest_task_exe_active ||
        (guest_job_call_active && guest_current == GUEST_EXECUTIVE))
        zc_fail("Exit during compilation or executive callback is unsupported");
    if (guest_current == GUEST_SYSTEM)
        guest_raise(GUEST_EXCEPT_BREAK);
    end_guest_current(0);
}
static int64_t guest_wait(enum guest_wait kind, void *slot, int64_t number) {
    if (!guest_task_bound || !slot)
        zc_fail("task wait needs a task-pointer slot");
    struct guest_fiber *self = &guest_fibers[guest_current];
    self->wait_kind = kind;
    self->wait_slot = slot;
    self->wait_number = number;
    while (!wait_ready(self)) {
        if (!guest_current && !next_guest(0)) {
            if (!guest_timer_pending() && !focused_key_wait_pending())
                zc_fail("task wait cannot progress");
            __asm__ volatile("yield");
        }
        host_task_yield(NULL);
    }
    self->wait_kind = GUEST_WAIT_NONE;
    return kind == GUEST_WAIT_BIRTH
               ? *(int64_t *)((unsigned char *)*(void **)slot + guest_number_off)
               : 0;
}
static int64_t host_birth_wait(int64_t *a) {
    return guest_wait(GUEST_WAIT_BIRTH, (void *)(uintptr_t)a[0], a[1]);
}
static int64_t host_death_wait(int64_t *a) {
    void **slot = (void **)(uintptr_t)a[0];
    if (!slot)
        zc_fail("DeathWait needs a task-pointer slot");
    if (a[1]) {
        void *target = *slot;
        struct guest_fiber *f = find_guest_task(target);
        if (f && target != guest_fibers[guest_current].words &&
            !f->started && !(*guest_flags(f) & GUEST_SUSPENDED)) {
            /* Give a newly spawned target its first cooperative slice before
             * requesting exit. This lets its entry install task_end_cb (the
             * guest equivalent of accepting the upstream EXIT message).
             * Without it, an immediate DeathWait(TRUE) could synchronously
             * discard the never-started fiber and skip that callback. */
            while (f->state == GUEST_RUNNABLE && !f->started)
                (void)host_task_yield(NULL);
        }
        if (valid_guest_task(target)) {
            /* Upstream asks the target's idle command server to run Exit;
             * this bootstrap has no server command loop for every task.
             * Reuse the task teardown path instead: it runs end callbacks,
             * kills descendants, and only returns once the target is dead. */
            int64_t kill_args[3] = {(int64_t)(uintptr_t)target, 1, 0};
            if (!host_kill(kill_args))
                zc_fail("DeathWait could not request task exit");
        }
    }
    return guest_wait(GUEST_WAIT_DEATH, slot, 0);
}
static int64_t host_task_wait(int64_t *a) {
    void *target = a[0] ? (void *)(uintptr_t)a[0] : guest_fibers[guest_current].words;
    if (!valid_guest_task(target))
        return 0;
    struct guest_fiber *self = &guest_fibers[guest_current];
    struct guest_fiber *target_fiber = find_guest_task(target);
    unsigned trace_wait = stock_startos_probe_trace &&
                          stock_startos_wait_trace_count++ < 16;
    if (trace_wait) {
        char breadcrumb[256];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: TaskWait enter caller=%u target=%u prompt=%lld caller_flags=%08x target_flags=%08x target_state=%u started=%u yields=%llu\n",
                 guest_current,
                 target_fiber ? (unsigned)(target_fiber - guest_fibers) : GUEST_TASKS,
                 (long long)a[1], *guest_flags(self),
                 target_fiber ? *guest_flags(target_fiber) : 0,
                 target_fiber ? target_fiber->state : GUEST_DONE,
                 target_fiber ? target_fiber->started : 0,
                 (unsigned long long)stock_startos_wait_yield_trace_count);
        zc_output(breadcrumb);
    }
    self->wait_target = target;
    (void)guest_wait(GUEST_WAIT_IDLE, &self->wait_target, !!a[1]);
    if (trace_wait) {
        char breadcrumb[256];
        target_fiber = find_guest_task(target);
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: TaskWait returned caller=%u target=%u target_flags=%08x target_state=%u yields=%llu\n",
                 guest_current,
                 target_fiber ? (unsigned)(target_fiber - guest_fibers) : GUEST_TASKS,
                 target_fiber ? *guest_flags(target_fiber) : 0,
                 target_fiber ? target_fiber->state : GUEST_DONE,
                 (unsigned long long)stock_startos_wait_yield_trace_count);
        zc_output(breadcrumb);
    }
    return 0;
}
static int guest_task_idle(void *target, int cmd_line_prompt) {
    if (!valid_guest_task(target))
        return 1;
    void *filter = *(void **)((unsigned char *)target + guest_input_filter_off);
    struct guest_fiber *input = find_guest_task(filter);
    if (filter == guest_fibers[guest_current].words || !input ||
        !valid_guest_task(filter))
        return 1;
    unsigned char *ctrl = (unsigned char *)filter + guest_server_ctrl_off;
    return *(void **)ctrl == ctrl && (*guest_flags(input) & GUEST_IDLE) &&
           (!cmd_line_prompt || (*guest_flags(input) & GUEST_CMD_LINE_PROMPT));
}
static int64_t host_task_wait_timeout(int64_t *a) {
    void *target = a[0] ? (void *)(uintptr_t)a[0]
                        : guest_fibers[guest_current].words;
    int64_t timeout_ms = a[1];
    if (timeout_ms < 0)
        zc_fail("TaskWaitTimeout requires a nonnegative timeout");
    if (!valid_guest_task(target) || guest_task_idle(target, !!a[2]))
        return 1;
    struct guest_fiber *self = &guest_fibers[guest_current];
    self->wait_target = target;
    self->wait_slot = &self->wait_target;
    self->wait_number = !!a[2];
    self->wait_deadline = deadline_after_milliseconds((uint64_t)timeout_ms);
    self->wait_kind = GUEST_WAIT_IDLE_TIMEOUT;
    for (;;) {
        if (guest_task_idle(target, !!a[2])) {
            self->wait_kind = GUEST_WAIT_NONE;
            return 1;
        }
        if ((int64_t)(counter_now() - self->wait_deadline) >= 0) {
            self->wait_kind = GUEST_WAIT_NONE;
            return 0;
        }
        if (!guest_current && !next_guest(0) && !guest_timer_pending())
            zc_fail("timed task wait cannot progress");
        (void)host_task_yield(NULL);
        __asm__ volatile("yield");
    }
}
static struct guest_job *post_guest_message(void *server_task, void *master,
                                            int64_t code, int64_t arg1, int64_t arg2,
                                            int64_t flags) {
    struct guest_fiber *server = find_guest_task(server_task);
    if (!server || (master && !valid_guest_task(master)))
        return NULL;
    int is_device_key = master == NULL && (code == 2 || code == 3);
    if (is_device_key) {
        guest_keyboard_post_initial_target = server - guest_fibers;
        guest_keyboard_post_initial_flags = *guest_flags(server);
        guest_keyboard_post_filter_hops = 0;
    }
    if (*(void **)((unsigned char *)server->words + guest_popup_off) &&
        !(*guest_flags(server) & GUEST_FILTER_INPUT))
        return NULL;
    if (code == INT64_MIN)
        zc_fail("message code out of range");
    for (unsigned hops = 0; hops < GUEST_TASKS &&
            (*guest_flags(server) & GUEST_FILTER_INPUT) &&
            !(flags & GUEST_JOBF_DONT_FILTER); hops++) {
        void *next = *(void **)((unsigned char *)server->words + guest_next_filter_off);
        server = find_guest_task(next);
        if (!server)
            return NULL;
        if (is_device_key)
            guest_keyboard_post_filter_hops++;
        if (hops + 1 == GUEST_TASKS)
            zc_fail("input filter cycle");
    }
    if (is_device_key) {
        guest_keyboard_post_final_target = server - guest_fibers;
        guest_keyboard_post_final_flags = *guest_flags(server);
    }
    if (master == NULL && (code == 2 || code == 3) && server) {
        guest_keyboard_last_final_target = server - guest_fibers;
        guest_keyboard_last_final_target_flags = *guest_flags(server);
    }
    int64_t first_code = code < 0 ? -code : code;
    int64_t second_code = code < 0 ? first_code + 1 : -1;
    if (first_code >= 64 || second_code >= 64)
        zc_fail("message code out of range");
    unsigned needed = code < 0 ? 2 : 1;
    /* Pointer motion is a latest-state notification, unlike button/key
     * transitions. If the recipient has not consumed the immediately
     * preceding move, replace its coordinates instead of allowing high-rate
     * tablet input to exhaust the bounded shared guest-job pool. Do not scan
     * past another event: that preserves all input ordering barriers. */
    if (code == GUEST_MESSAGE_MS_MOVE && needed == 1) {
        struct guest_job *head = guest_job_head(server);
        struct guest_job *last = head->last;
        if (last != head && last->job_code == GUEST_JOBT_MESSAGE &&
            last->message_code == GUEST_MESSAGE_MS_MOVE &&
            last->master_task == master && last->flags == flags) {
            last->aux1 = arg1;
            last->aux2 = arg2;
            *guest_flags(server) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
            return last;
        }
    }
    if (guest_job_count > GUEST_JOBS_MAX - needed) {
        /* Motion is replaceable state, so preserve the task and its queued
         * key/button transitions if unrelated traffic has filled the pool. */
        if (code == GUEST_MESSAGE_MS_MOVE && needed == 1)
            return NULL;
        zc_fail("guest message queue full");
    }
    struct guest_job *first = NULL;
    for (unsigned i = 0; i < needed; i++) {
        struct guest_job *job = __AIWNIOS_CAlloc(sizeof(*job), &data_heap);
        job->ctrl = (unsigned char *)server->words + guest_server_ctrl_off;
        job->job_code = GUEST_JOBT_MESSAGE;
        job->flags = flags;
        job->message_code = i ? second_code : first_code;
        job->aux1 = arg1;
        job->aux2 = arg2;
        job->master_task = master;
        guest_job_insert(guest_job_head(server), job);
        guest_job_track(job);
        if (!first)
            first = job;
    }
    *guest_flags(server) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
    /* Pinned TaskResetAwaitingMessage wakes each linked popup when a parent
     * receives a message. Keep IDLE until that popup actually scans it. */
    for (unsigned hops = 0; hops < GUEST_TASKS; hops++) {
        server = guest_popup_child(server);
        if (!server)
            break;
        *guest_flags(server) &= ~GUEST_AWAITING_MESSAGE;
    }
    return first;
}
static int64_t host_task_message(int64_t *a) {
    return (int64_t)(uintptr_t)post_guest_message((void *)(uintptr_t)a[0],
        (void *)(uintptr_t)a[1], a[2], a[3], a[4], a[5]);
}
static int64_t host_message_post(int64_t *a) {
    void *task = (void *)(uintptr_t)a[0];
    struct guest_fiber *server = find_guest_task(task);
    if (!server)
        return 0;
    int64_t flags = a[4];
    if (*guest_flags(server) & GUEST_INPUT_FILTER_TASK) {
        task = *(void **)((unsigned char *)task + guest_input_filter_off);
        flags |= GUEST_JOBF_DONT_FILTER;
    }
    (void)post_guest_message(task, NULL, a[1], a[2], a[3], flags);
    return 0;
}
static int64_t host_message_scan(int64_t *a) {
    guest_host_message_scan_calls++;
    guest_message_scan_last_task = guest_current;
    void *task = a[3] ? (void *)(uintptr_t)a[3] : guest_fibers[guest_current].words;
    struct guest_fiber *server = find_guest_task(task);
    if (server && !strcmp((const char *)((unsigned char *)server->words + guest_name_off),
                          "X-Caliber"))
        fprintf(stderr,
                "xcal_message_scan current=%u server=%ld explicit=%d task_exe=%d bg=%d\n",
                guest_current, (long)(server - guest_fibers), a[3] != 0,
                guest_task_exe_active, guest_background_dispatch);
    /* Until a focus/window router exists, the task reading its own queue
     * owns live keyboard input. Remote queue inspection never steals it. */
    if (server && server->words == guest_focus_task)
        poll_guest_keys();
    /* Pinned SerialDev/Message.ZC calls JobsHandler before inspecting the
     * current task's message queue. A MessageGet server can therefore run a
     * queued TaskExe without a separate explicit JobsHandler call. */
    if (server == &guest_fibers[guest_current] &&
        !dispatch_blocks_current()) {
        int64_t handle[2] = {0, (int64_t)(uintptr_t)task};
        (void)host_jobs_handler(handle);
        server = find_guest_task(task);
    }
    for (unsigned hops = 0; server && hops < GUEST_TASKS; hops++) {
        struct guest_job *head = guest_job_head(server);
        while (head->next != head) {
            struct guest_job *job = head->next;
            if (job->job_code != GUEST_JOBT_MESSAGE) {
                break; /* A future JobsHandler owns non-message requests. */
            }
            int64_t code = job->message_code, arg1 = job->aux1, arg2 = job->aux2;
            guest_job_unlink(job);
            guest_job_delete(job);
            /* SerialDev/Message.ZC discards key-description events when the
             * recipient inhibits them, even if the caller's mask includes
             * MESSAGE_KEY_DOWN. Keep the copied scan code after deletion. */
            if (code == 2 && ((uint64_t)arg2 & GUEST_SCF_KEY_DESC) &&
                (*(uint32_t *)((unsigned char *)server->words + guest_win_inhibit_off) &
                 GUEST_WIF_SELF_KEY_DESC))
                continue;
            if (code > 0 && code < 64 && ((uint64_t)a[2] & (1ull << code))) {
                if (code == 2 || code == 3) {
                    unsigned direction = code == 2 ? 0 : 1;
                    if (guest_current < GUEST_TASKS)
                        guest_message_scan_key_hits[guest_current][direction]++;
                    guest_message_scan_last_consumer = guest_current;
                    guest_message_scan_last_code = code;
                    guest_message_scan_last_arg1 = arg1;
                    guest_message_scan_last_arg2 = arg2;
                }
                if (a[0]) *(int64_t *)(uintptr_t)a[0] = arg1;
                if (a[1]) *(int64_t *)(uintptr_t)a[1] = arg2;
                return code;
            }
        }
        server = guest_popup_parent(server);
    }
    if (a[0]) *(int64_t *)(uintptr_t)a[0] = 0;
    if (a[1]) *(int64_t *)(uintptr_t)a[1] = 0;
    /* MessageScan is a poll. Blocking readers such as MessageGet and KeyGet
     * own the Yield path; polling and flushing must not schedule another task. */
    return 0;
}
static void host_guest_break_current_task(void) {
    if (guest_task_bound) {
        struct guest_fiber *self = &guest_fibers[guest_current];
        *(int64_t *)((unsigned char *)self->words + guest_wake_jiffy_off) = 0;
        /* A break can unwind past Sleep or MessageGet. Their stack-owned
         * wait fields must not survive into the caller's catch handler. */
        self->wait_kind = GUEST_WAIT_NONE;
        self->wait_slot = self->wait_target = NULL;
        self->wait_deadline = 0;
        self->key_wait_active = 0;
        struct guest_fiber *task = self;
        for (unsigned hops = 0; task && hops < GUEST_TASKS; hops++) {
            *guest_flags(task) &= ~GUEST_AWAITING_MESSAGE;
            task = guest_popup_child(task);
        }
        /* Like the stock Break(), discard queued messages before throwing.
         * The host source store has no native drive/block locks to release. */
        int64_t flush[1] = {(int64_t)(uintptr_t)self->words};
        (void)host_flush_messages(flush);
    }
    guest_raise(GUEST_EXCEPT_BREAK);
}
/* BreakUnlock forwards a pending break here only after removing the lock.
 * Other tasks receive it on their next normal cooperative resumption. */
static int64_t host_guest_break_unlocked(int64_t *a) {
    struct guest_fiber *target = find_guest_task((void *)(uintptr_t)a[0]);
    if (!target || !valid_guest_task(target->words)) return 0;
    if (*guest_flags(target) & (1u << 12)) {
        (void)post_guest_message(target->words, NULL, 2, 0x1c,
                                 INT64_C(0x20100000201), 0);
        return 0;
    }
    *guest_flags(target) &= ~GUEST_AWAITING_MESSAGE;
    if (guest_task_bound && target == &guest_fibers[guest_current])
        host_guest_break_current_task();
    target->break_pending = 1;
    return 0;
}
static void guest_process_ctrl_alt_break(void) {
    if (!guest_ctrl_alt_break_requested) return;
    guest_ctrl_alt_break_requested = 0;
    struct guest_fiber *target = find_guest_task(guest_focus_task);
    if (!target || !valid_guest_task(target->words) ||
        (*(uint32_t *)((unsigned char *)target->words + guest_win_inhibit_off) & 1u))
        return;
    uint32_t *flags = guest_flags(target);
    if (*flags & (1u << 10)) {
        *flags = (*flags & ~(1u << 10)) | (1u << 11);
    } else if (*flags & (1u << 12)) {
        (void)post_guest_message(target->words, NULL, 2, 0x1c,
                                 INT64_C(0x20100000201), 0);
    } else {
        *flags &= ~GUEST_AWAITING_MESSAGE;
        target->break_pending = 1;
    }
}
static int64_t host_ctrl_alt_break_queued(int64_t *a) {
    (void)a;
    return guest_ctrl_alt_break_requested;
}
static int64_t host_ctrl_alt_dispatch(int64_t *a) {
    if (!guest_task_bound || a[0] != 2 ||
        (a[3] && (void *)(uintptr_t)a[3] !=
                     guest_fibers[guest_current].words))
        return 0;
    uint64_t scan = (uint64_t)a[2];
    if ((scan & GUEST_SCF_KEY_DESC) ||
        (scan & ((1ull << 10) | (1ull << 11))) !=
            ((1ull << 10) | (1ull << 11)))
        return 0;
    int64_t key_char = a[1] & 0xff;
    if (key_char >= 1 && key_char <= 26 && (scan & (1ull << 10)))
        key_char = 'A' + key_char - 1;
    if (key_char >= 'a' && key_char <= 'z')
        key_char = key_char - 'a' + 'A';
    int64_t letter = key_char - 'A';
    uint64_t callback = guest_ctrl_alt_callback(letter);
    if (!callback)
        return 0;
    if (guest_ctrl_alt_callback_in_irq(letter)) {
        /* The stock IRQ sets a flag; the cooperative scheduler processes it
         * at Yield. Do not raise Break or switch tasks in a message scan. */
        if (letter == ('C' - 'A')) {
            guest_ctrl_alt_break_requested = 1;
            return 1;
        }
        return 0;
    }
    FFI_CALL_TOS_1((void *)(uintptr_t)callback, scan);
    return 1;
}
static int64_t host_xcaliber_message_trace(int64_t *a) {
    struct guest_fiber *fiber = find_guest_task((void *)(uintptr_t)a[3]);
    if (!fiber || strcmp((const char *)((unsigned char *)fiber->words +
                                        guest_name_off), "X-Caliber"))
        return 0;
    const char *name = fiber ? (const char *)((unsigned char *)fiber->words +
                                              guest_name_off) : "unknown";
    fprintf(stderr, "xcal_guest_message task=%s raw_task=%016lx type=%ld ch=%ld scan=0x%016lx\n",
            name, (unsigned long)a[3], (long)a[0], (long)a[1],
            (unsigned long)a[2]);
    if (a[0] == 2 && !a[1] &&
        (((uint64_t)a[2] & 0xffu) == 0x4b ||
         ((uint64_t)a[2] & 0xffu) == 0x4d ||
         ((uint64_t)a[2] & 0xffu) == 0x01))
        guest_xcal_frame_trace_budget = 128;
    if (a[0] == 2 && !a[1] &&
        (((uint64_t)a[2] & 0xffu) == 0x4b ||
         ((uint64_t)a[2] & 0xffu) == 0x4d ||
         ((uint64_t)a[2] & 0xffu) == 0x01))
        guest_xcal_ode_trace_budget = 16;
    if ((a[0] == 2 || a[0] == 3) && !a[1] &&
        (((uint64_t)a[2] & 0xffu) == 0x4b ||
         ((uint64_t)a[2] & 0xffu) == 0x4d))
        guest_xcal_input_trace_budget = 12;
    return 0;
}
static int64_t host_xcaliber_frame_trace(int64_t *a) {
    struct guest_fiber *fiber = find_guest_task((void *)(uintptr_t)a[1]);
    if (!fiber || strcmp((const char *)((unsigned char *)fiber->words +
                                        guest_name_off), "X-Caliber") ||
        !guest_xcal_frame_trace_budget)
        return 0;
    fprintf(stderr, "xcal_frame_stage count=%lu stage=%ld current=%u\n",
            (unsigned long)++guest_xcal_frame_trace_count, (long)a[0],
            guest_current);
    if (a[0] == 6)
        guest_xcal_yield_trace_budget = 32;
    guest_xcal_frame_trace_budget--;
    return 0;
}
static int64_t host_xcaliber_input_trace(int64_t *a) {
    struct guest_fiber *fiber = find_guest_task((void *)(uintptr_t)a[0]);
    double ship_x, ship_y;
    memcpy(&ship_x, &a[8], sizeof(ship_x));
    memcpy(&ship_y, &a[9], sizeof(ship_y));
    if (!guest_xcal_input_trace_budget)
        return 0;
    fprintf(stderr, "xcal_input_state task=%016lx slot=%ld title=%s "
            "t_left_bits=%016lx t_right_bits=%016lx bitmap_left=%ld "
            "bitmap_right=%ld left_flags=%lx right_flags=%lx exploding=%ld "
            "ship_x=%.3f ship_y=%.3f "
            "current=%u\n",
            (unsigned long)a[0], fiber ? (long)(fiber - guest_fibers) : -1L,
            fiber ? (const char *)((unsigned char *)fiber->words + guest_name_off)
                  : "unknown",
            (unsigned long)a[1], (unsigned long)a[2], (long)a[3],
            (long)a[4], (unsigned long)a[5], (unsigned long)a[6],
            (long)a[7], ship_x, ship_y, guest_current);
    guest_xcal_input_trace_budget--;
    return 0;
}
static int64_t host_xcaliber_ode_trace(int64_t *a) {
    struct guest_fiber *fiber = find_guest_task((void *)(uintptr_t)a[0]);
    if (!fiber || strcmp((const char *)((unsigned char *)fiber->words +
                                        guest_name_off), "X-Caliber") ||
        !guest_xcal_ode_trace_budget)
        return 0;
    fprintf(stderr, "xcal_ode_loop timeout_bits=%016lx desired_bits=%016lx "
            "ode_t_bits=%016lx fps_bits=%016lx frame_d_bits=%016lx "
            "guest_tS_bits=%016lx host_now_ns=%016lx\n",
            (unsigned long)a[1], (unsigned long)a[2], (unsigned long)a[3],
            (unsigned long)a[4], (unsigned long)a[5],
            (unsigned long)guest_tS_bits,
            (unsigned long)host_monotonic_ns(NULL));
    guest_xcal_ode_trace_budget--;
    return 0;
}
static int64_t host_xcaliber_fire_trace(int64_t *a) {
    fprintf(stderr, "xcal_fire phase=%ld level=%ld shots=%ld x=%ld y=%ld\n",
            (long)a[0], (long)a[1], (long)a[2], (long)a[3], (long)a[4]);
    return 0;
}
static int64_t host_xcaliber_message_scan_trace(int64_t *a) {
    struct guest_fiber *fiber = find_guest_task((void *)(uintptr_t)a[0]);
    /* Source-compiled MessageScan calls do not pass through the host-bound
     * MessageScan implementation. Poll host input at the source entry hook
     * so a focused graphical app can receive device events. A source task may
     * be executing inside the System server's JobRunOne dispatch, so its
     * logical task (Fs) can differ from guest_current. This is input
     * collection only: it must never yield or switch tasks. */
    if (fiber && fiber->words == guest_focus_task)
        poll_guest_keys();
    if (fiber && !strcmp((const char *)((unsigned char *)fiber->words +
                                       guest_name_off), "X-Caliber")) {
        guest_xcal_message_scans++;
        guest_xcal_last_scan_task = fiber - guest_fibers;
        struct guest_job *head = guest_job_head(fiber);
        if (head->next != head) {
            struct guest_job *job = (struct guest_job *)head->next;
            guest_xcal_scans_with_pending++;
            guest_xcal_last_pending_code = job->job_code == GUEST_JOBT_MESSAGE
                ? job->message_code : -job->job_code;
        }
    }
    return 0;
}
static int64_t host_focus_trace(int64_t *a) {
    const char *site = (const char *)(uintptr_t)a[0];
    if (a[1] == a[2])
        return 0;
    struct guest_fiber *old_focus = find_guest_task((void *)(uintptr_t)a[1]);
    struct guest_fiber *new_focus = find_guest_task((void *)(uintptr_t)a[2]);
    const char *old_name = old_focus ? (const char *)((unsigned char *)old_focus->words + guest_name_off) : "none";
    const char *new_name = new_focus ? (const char *)((unsigned char *)new_focus->words + guest_name_off) : "none";
    fprintf(stderr, "guest_focus_mutation site=%s old=%s/%ld new=%s/%ld\n",
            site ? site : "?",
            old_name, old_focus ? (long)(old_focus - guest_fibers) : -1L,
            new_name, new_focus ? (long)(new_focus - guest_fibers) : -1L);
    return 0;
}
static uint64_t guest_keyboard_bitmap_updates;
static uint64_t guest_keyboard_bitmap_misses;
static void guest_keyboard_bitmap_update(const char *field, unsigned scan_code,
                                        uint8_t type) {
    CHashGlblVar *global;
    CMemberLst *member;
    uint32_t *bitmap;
    unsigned word = scan_code >> 5;
    uint32_t mask = 1u << (scan_code & 31);
    if (!Fs || !Fs->hash_table || word >= 8 || (type != 2 && type != 3)) {
        guest_keyboard_bitmap_misses++;
        return;
    }
    global = (CHashGlblVar *)HashFind("kbd", Fs->hash_table,
                                      HTT_GLBL_VAR, 1);
    if (!global || !global->data_addr || !global->var_class) {
        guest_keyboard_bitmap_misses++;
        return;
    }
    member = guest_class_member(global->var_class, field);
    if (!member || !member->member_class || member->off < 0 ||
        member->member_class->sz != (int64_t)sizeof(uint32_t) ||
        member->dim.total_cnt < 8 ||
        member->off > global->var_class->sz -
                      8 * (int64_t)sizeof(uint32_t)) {
        guest_keyboard_bitmap_misses++;
        return;
    }
    bitmap = (uint32_t *)((uint8_t *)global->data_addr + member->off);
    if (type == 2)
        bitmap[word] |= mask;
    else
        bitmap[word] &= ~mask;
    guest_keyboard_bitmap_updates++;
}
static int guest_keyboard_bitmap_read(const char *field, unsigned scan_code) {
    CHashGlblVar *global;
    CMemberLst *member;
    uint32_t word;
    if (!Fs || !Fs->hash_table || scan_code >= 256)
        return -1;
    global = (CHashGlblVar *)HashFind("kbd", Fs->hash_table,
                                      HTT_GLBL_VAR, 1);
    if (!global || !global->data_addr || !global->var_class)
        return -1;
    member = guest_class_member(global->var_class, field);
    if (!member || !member->member_class || member->off < 0 ||
        member->member_class->sz != (int64_t)sizeof(uint32_t) ||
        member->dim.total_cnt < 8 ||
        member->off > global->var_class->sz -
                      8 * (int64_t)sizeof(uint32_t))
        return -1;
    memcpy(&word, (uint8_t *)global->data_addr + member->off +
           (scan_code >> 5) * sizeof(word), sizeof(word));
    return !!(word & (1u << (scan_code & 31)));
}
static void guest_keyboard_scan_state_update(uint8_t type, uint64_t scan) {
    unsigned merged = (unsigned)(scan & 0xff);
    unsigned raw = (unsigned)((scan >> 32) & 0xff);
    if (!merged)
        return;
    if (!raw)
        raw = merged;
    guest_keyboard_bitmap_update("down_bitmap", merged, type);
    guest_keyboard_bitmap_update("down_bitmap2", raw, type);
    if (type == 2) { /* MESSAGE_KEY_DOWN */
        CHashGlblVar *kbd = (CHashGlblVar *)HashFind(
            "kbd", Fs->hash_table, HTT_GLBL_VAR, 1);
        if (kbd && kbd->data_addr && kbd->var_class)
            guest_store_i64_member(kbd->data_addr, kbd->var_class,
                guest_class_member(kbd->var_class, "last_down_scan_code"), (int64_t)scan);
    }
}
static int64_t poll_guest_keys(void) {
    if (!key_reader)
        return 0;
    guest_keyboard_route_polls++;
    void *task = guest_focus_task;
    if (task != guest_keyboard_focus_last_polled) {
        struct guest_fiber *old_fiber = find_guest_task(guest_keyboard_focus_last_polled);
        struct guest_fiber *new_fiber = find_guest_task(task);
        int64_t old_focus = old_fiber
            ? (int64_t)(old_fiber - guest_fibers)
            : -1;
        int64_t new_focus = new_fiber ? (int64_t)(new_fiber - guest_fibers) : -1;
        if (guest_keyboard_focus_changes_during_poll++ == 0) {
            guest_keyboard_focus_change_first_old = old_focus;
            guest_keyboard_focus_change_first_new = new_focus;
        }
        guest_keyboard_focus_change_last_old = old_focus;
        guest_keyboard_focus_change_last_new = new_focus;
        const char *old_name = old_fiber
            ? (const char *)((unsigned char *)old_fiber->words + guest_name_off)
            : "none";
        const char *new_name = new_fiber
            ? (const char *)((unsigned char *)new_fiber->words + guest_name_off)
            : "none";
        fprintf(stderr,
                "guest_focus_poll_transition current=%u old=%s/%ld new=%s/%ld xcal_scans=%lu\n",
                guest_current, old_name, (long)old_focus, new_name,
                (long)new_focus, (unsigned long)guest_xcal_message_scans);
        guest_keyboard_focus_last_polled = task;
    }
    /* The shell retains its keyboard while it is idle. Only an explicitly
     * focused child may take device input during background dispatch. */
    if (guest_background_dispatch) {
        if (!valid_guest_task(task)) {
            struct guest_fiber *invalid = find_guest_task(task);
            guest_focus_invalid_resets++;
            guest_focus_invalid_task = invalid ? invalid - guest_fibers : -1;
            guest_focus_task = NULL;
            return 0;
        }
        if (task == guest_fibers[0].words)
            return 0;
    }
    if (!valid_guest_task(task)) {
        struct guest_fiber *invalid = find_guest_task(task);
        guest_focus_invalid_resets++;
        guest_focus_invalid_task = invalid ? invalid - guest_fibers : -1;
        guest_focus_task = NULL;
        task = guest_fibers[guest_current].words;
    }
    struct guest_fiber *target_fiber = find_guest_task(task);
    guest_keyboard_route_last_target = target_fiber
        ? (int64_t)(target_fiber - guest_fibers) : -1;
    int64_t last_code = 0;
    for (unsigned i = 0; i < 32; i++) {
        uint8_t type;
        uint64_t ch, sc;
        if (!key_reader(&type, &ch, &sc))
            break;
        guest_keyboard_route_reads++;
        guest_keyboard_route_last_type = type;
        guest_keyboard_route_last_arg1 = (int64_t)ch;
        guest_keyboard_route_last_arg2 = (int64_t)sc;
        if (type != 2 && type != 3)
            continue;
        target_fiber = find_guest_task(task);
        guest_keyboard_route_event_target = target_fiber
            ? (int64_t)(target_fiber - guest_fibers) : -1;
        fprintf(stderr,
                "input_route current=%u focus=%ld target=%ld/%s type=%u ch=%lu scan=0x%016lx xcal_scans=%lu\n",
                guest_current,
                find_guest_task(guest_focus_task)
                    ? (long)(find_guest_task(guest_focus_task) - guest_fibers) : -1L,
                target_fiber ? (long)(target_fiber - guest_fibers) : -1L,
                target_fiber ? (const char *)((unsigned char *)target_fiber->words + guest_name_off) : "none",
                (unsigned)type, (unsigned long)ch, (unsigned long)sc,
                (unsigned long)guest_xcal_message_scans);
        /* Stock keyboard IRQs flag Ctrl-Alt-C for the scheduler; this bridge
         * observes the key by polling and defers its processing until Yield. */
        if (type == 2 && target_fiber &&
            ((int64_t)ch == 3 || (int64_t)ch == 'c' || (int64_t)ch == 'C') &&
            ((sc & ((1ull << 10) | (1ull << 11))) ==
             ((1ull << 10) | (1ull << 11))) &&
            guest_ctrl_alt_callback('C' - 'A') &&
            guest_ctrl_alt_callback_in_irq('C' - 'A')) {
            /* Scheduler handles SYS_CTRL_ALT_C on Yield. Consuming this key
             * here also prevents MessageGet from dispatching it a second time. */
            guest_ctrl_alt_break_requested = 1;
            guest_keyboard_scan_state_update(type, sc);
            continue;
        }
        int64_t route_target = guest_keyboard_route_event_target;
        int64_t route_recipient = -1;
        guest_keyboard_route_next_filter = -1;
        guest_keyboard_route_initial_flags = target_fiber
            ? *guest_flags(target_fiber) : 0;
        guest_keyboard_route_next_flags = 0;
        if (target_fiber) {
            struct guest_fiber *next_filter = find_guest_task(
                *(void **)((unsigned char *)target_fiber->words + guest_next_filter_off));
            guest_keyboard_route_next_filter = next_filter
                ? (int64_t)(next_filter - guest_fibers) : -1;
            guest_keyboard_route_next_flags = next_filter
                ? *guest_flags(next_filter) : 0;
        }
        guest_keyboard_scan_state_update(type, sc);
        void *posted = post_guest_message(task, NULL,
                                          type, (int64_t)ch, (int64_t)sc, 0);
        if (posted)
        {
            struct guest_job *job = posted;
            struct guest_fiber *recipient = job->ctrl && guest_server_ctrl_off >= 0
                ? find_guest_task((unsigned char *)job->ctrl - guest_server_ctrl_off)
                : NULL;
            route_recipient = recipient ? (int64_t)(recipient - guest_fibers) : -1;
            if (target_fiber && !strcmp((const char *)((unsigned char *)target_fiber->words +
                                                       guest_name_off), "X-Caliber")) {
                guest_xcal_focus_posts++;
                guest_xcal_last_focus_post_type = type;
                guest_xcal_last_focus_post_scan = (int64_t)sc;
            }
            guest_keyboard_route_final_target = recipient
                ? (int64_t)(recipient - guest_fibers) : -1;
            guest_keyboard_route_posts++;
            last_code = type;
        }
        else {
            guest_keyboard_route_final_target = -1;
            guest_keyboard_route_drops++;
        }
        uint64_t trace_slot = guest_key_route_trace_count++ % GUEST_KEY_ROUTE_TRACE_MAX;
        guest_key_route_trace_type[trace_slot] = type;
        guest_key_route_trace_target[trace_slot] = route_target;
        guest_key_route_trace_recipient[trace_slot] = route_recipient;
        guest_key_route_trace_scan[trace_slot] = (int64_t)sc;
    }
    return last_code;
}
static int64_t host_kbd_mouse_handler(int64_t *a) {
    if (a[1])
        zc_fail("KbdMouseHandler mouse polling is unsupported");
    guest_fibers[guest_current].last_polled_key_code = a[0]
        ? poll_guest_keys() : 0;
    return 0;
}
static int64_t host_zc_tablet_sample(int64_t *a) {
    (void)a;
    return zc_tablet_sample();
}
static int64_t host_kbd_messages_queue(int64_t *a) {
    (void)a;
    struct guest_fiber *f = &guest_fibers[guest_current];
    int64_t result = f->last_polled_key_code;
    f->last_polled_key_code = 0;
    return result;
}
static uint64_t guest_ctrl_alt_callback(int64_t index) {
    if (index < 0 || index >= 26)
        return 0;
    CHashGlblVar *global = Fs && Fs->hash_table
        ? (CHashGlblVar *)HashFind("keydev", Fs->hash_table, HTT_GLBL_VAR, 1)
        : NULL;
    if (global && global->data_addr && global->var_class) {
        CMemberLst *member = guest_class_member(global->var_class,
                                                "fp_ctrl_alt_cbs");
        if (global->var_class->sz >= (int64_t)sizeof(void *) && member &&
            member->off >= 0 &&
            member->off <= global->var_class->sz - (int64_t)sizeof(void *)) {
            uint64_t *callbacks = NULL;
            memcpy(&callbacks, (unsigned char *)global->data_addr + member->off,
                   sizeof(callbacks));
            if (callbacks && callbacks[index])
                return callbacks[index];
        }
    }
    return guest_ctrl_alt_cbs[index];
}
static int guest_ctrl_alt_copy_desc(int64_t index, int shift,
                                    char *dst, size_t capacity) {
    CHashGlblVar *global = Fs && Fs->hash_table
        ? (CHashGlblVar *)HashFind("keydev", Fs->hash_table, HTT_GLBL_VAR, 1)
        : NULL;
    const char *field = shift ? "ctrl_alt_shift_descs"
                              : "ctrl_alt_no_shift_descs";
    CMemberLst *member;
    uint64_t *entries = NULL;
    uintptr_t array, string;
    if (dst && capacity) dst[0] = 0;
    if (index < 0 || index >= 26 || !dst || !capacity || !global ||
        !global->data_addr || !global->var_class)
        return 0;
    member = guest_class_member(global->var_class, field);
    if (global->var_class->sz < (int64_t)sizeof(entries) || !member ||
        member->off < 0 ||
        member->off > global->var_class->sz - (int64_t)sizeof(entries))
        return 0;
    memcpy(&entries, (unsigned char *)global->data_addr + member->off,
           sizeof(entries));
    array = (uintptr_t)entries;
    if (!array || array > UINTPTR_MAX - 26 * sizeof(uint64_t) ||
        !((array >= (uintptr_t)data_arena &&
           array + 26 * sizeof(uint64_t) <= (uintptr_t)data_arena + sizeof(data_arena)) ||
          (array >= (uintptr_t)code_arena &&
           array + 26 * sizeof(uint64_t) <= (uintptr_t)code_arena + sizeof(code_arena))))
        return 0;
    memcpy(&string, (unsigned char *)entries + index * sizeof(uint64_t),
           sizeof(string));
    if (!string)
        return 0;
    for (size_t i = 0; i < capacity; i++) {
        uintptr_t address = string + i;
        if (address < string ||
            !((address >= (uintptr_t)data_arena &&
               address < (uintptr_t)data_arena + sizeof(data_arena)) ||
              (address >= (uintptr_t)code_arena &&
               address < (uintptr_t)code_arena + sizeof(code_arena)))) {
            dst[0] = 0;
            return 0;
        }
        dst[i] = *(const char *)address;
        if (!dst[i])
            return i != 0;
    }
    dst[capacity - 1] = 0;
    return 1;
}
static int guest_ctrl_alt_callback_in_irq(int64_t index) {
    CHashGlblVar *global = Fs && Fs->hash_table
        ? (CHashGlblVar *)HashFind("keydev", Fs->hash_table, HTT_GLBL_VAR, 1)
        : NULL;
    if (!global || !global->data_addr || !global->var_class)
        return 0;
    CMemberLst *member = guest_class_member(global->var_class,
                                            "ctrl_alt_in_irq_flags");
    if (global->var_class->sz < (int64_t)sizeof(uint64_t) || !member ||
        member->off < 0 ||
        member->off > global->var_class->sz - (int64_t)sizeof(uint64_t))
        return 0;
    uint64_t flags = 0;
    memcpy(&flags, (unsigned char *)global->data_addr + member->off,
           sizeof(flags));
    return (flags & (1ull << index)) != 0;
}
static int64_t host_put_key(int64_t *a) {
    guest_host_put_key_calls++;
    guest_host_put_key_last_char = a[0];
    guest_host_put_key_last_task = (int64_t)guest_current;
    guest_host_put_key_last_doc_active = 0;
    if (!guest_task_bound)
        return 0;
    if (a[0] == 0x1b) {
        CHashGlblVar *clear = (CHashGlblVar *)HashFind(
            "bootstrap_mesh_overlay_clear", Fs->hash_table, HTT_GLBL_VAR, 1);
        if (clear && clear->data_addr)
            *(uint64_t *)clear->data_addr = 1;
    }
    uint64_t scan = (uint64_t)a[1];
    if ((*(uint32_t *)((unsigned char *)guest_fibers[guest_current].words +
                       guest_display_flags_off) & (1u << 2)) ||
        (scan & GUEST_SCF_KEY_DESC))
        return 0;
    /* Message.ZC's KeyGet is compiled before KeyDev.ZC and retains this
     * bootstrap echo target. Once the graphical task installs its document
     * device, honor that real output chain (including editor/navigation keys)
     * instead of sending its input to the hidden bootstrap text console. */
    if (guest_keydev_put_key &&
        (*guest_flags(&guest_fibers[guest_current]) & GUEST_INPUT_FILTER_TASK)) {
        FFI_CALL_TOS_2(guest_keydev_put_key, a[0], a[1]);
        return 0;
    }
    if (gui_terminal_active && guest_keydev_put_key) {
        CHashFun *editor_put_key = (CHashFun *)HashFind(
            "BootstrapGuiTerminalEditorPutKey", Fs->hash_table, HTT_FUN, 1);
        if (editor_put_key && editor_put_key->fun_ptr &&
            editor_put_key->argc == 2 &&
            !(editor_put_key->base.base.type & HTF_EXTERN) &&
            FFI_CALL_TOS_2(editor_put_key->fun_ptr, a[0], a[1]))
            return 0;
        /* DocEd also runs in ordinary popup/server tasks, outside the
         * terminal registry. Its echoed keys must reach KDDocPutKey for
         * button selection, form navigation and editable document input. */
        CHashFun *doc_put = (CHashFun *)HashFind(
            "DocPut", Fs->hash_table, HTT_FUN, 1);
        if (doc_put && doc_put->fun_ptr && doc_put->argc == 1 &&
            !(doc_put->base.base.type & HTF_EXTERN) &&
            FFI_CALL_TOS_1(doc_put->fun_ptr, 0)) {
            guest_host_put_key_last_doc_active = 1;
            FFI_CALL_TOS_2(guest_keydev_put_key, a[0], a[1]);
            return 0;
        }
    }
    if (a[0] >= 32 && a[0] < 127) {
        char shown[2] = {(char)a[0], 0};
        zc_output(shown);
        guest_task_text_output(shown);
    }
    return 0;
}
static int64_t host_keymap_family_print(int64_t *a) {
    /* TaskBridge's graphical shell has its own bounded line editor rather
     * than the full upstream DocTerm key-description device. Report exactly
     * the command-line controls that its tested input path implements. */
    static const char bindings[] =
        "Bootstrap terminal keys:\n"
        "Left/Right: edit command line\n"
        "Home/End: move to start/end\n"
        "Backspace/Delete: remove characters\n"
        "Up: recall previous command\n"
        "Down: clear command line\n"
        "Return: run command\n";
    if (a[0] || !a[1])
        return 0;
    zc_output(bindings);
    guest_task_text_output(bindings);
    return (int64_t)(sizeof(bindings) - 1);
}
static int64_t host_str_len(int64_t *a) {
    const char *s = (const char *)(uintptr_t)a[0];
    if (!s)
        zc_fail("StrLen source is null");
    for (size_t n = 0; n <= 1024 * 1024; n++)
        if (!s[n])
            return (int64_t)n;
    zc_fail("StrLen exceeds 1 MiB");
    return 0;
}
void zc_task_caller_entry(void);

uintptr_t zc_task_caller(void *task_ptr, int64_t depth, int64_t saved_context,
                        uintptr_t frame, uintptr_t return_pc) {
    if (!guest_task_bound || guest_current >= GUEST_TASKS || depth < 0)
        return 0;
    struct guest_fiber *current = &guest_fibers[guest_current];
    struct guest_fiber *fiber = task_ptr ? find_guest_task(task_ptr) : current;
    if (!fiber)
        return 0;

    unsigned char *stack = fiber->large_stack ? fiber->large_stack : fiber->stack;
    size_t stack_size = fiber->large_stack ? fiber->stack_size : sizeof(fiber->stack);
    uintptr_t low = (uintptr_t)stack;
    uintptr_t high = low + stack_size;
    if (fiber != current || saved_context) {
        frame = (uintptr_t)fiber->context[10]; /* x29 */
        return_pc = (uintptr_t)fiber->context[11]; /* x30 */
        uintptr_t saved_sp = (uintptr_t)fiber->context[12];
        if (saved_sp > low)
            low = saved_sp;
    }

    /* Guest frames and native FFI frames both save x29/x30 as a pair.
     * Follow only aligned, ascending frame records within the owned stack. */
    while (depth--) {
        if ((frame & 15) || frame < low || frame > high - 2 * sizeof(uintptr_t))
            return 0;
        const uintptr_t *record = (const uintptr_t *)frame;
        return_pc = record[1];
        low = frame + 2 * sizeof(uintptr_t);
        frame = record[0];
    }
    return return_pc;
}

static int64_t host_unused_stack(int64_t *a) {
    struct guest_fiber *fiber = a[0]
        ? find_guest_task((void *)(uintptr_t)a[0])
        : guest_task_bound && guest_current < GUEST_TASKS
            ? &guest_fibers[guest_current] : NULL;
    if (!fiber)
        return 0;

    uintptr_t stack_pointer;
    if (fiber == (guest_task_bound && guest_current < GUEST_TASKS
                  ? &guest_fibers[guest_current] : NULL)) {
        __asm__ volatile("mov %0, sp" : "=r"(stack_pointer));
    } else {
        stack_pointer = (uintptr_t)fiber->context[12];
    }
    unsigned char *stack = fiber->large_stack ? fiber->large_stack : fiber->stack;
    size_t stack_size = fiber->large_stack ? fiber->stack_size : sizeof(fiber->stack);
    uintptr_t stack_base = (uintptr_t)stack;
    if (stack_pointer < stack_base || stack_pointer > stack_base + stack_size)
        return 0;
    return (int64_t)(stack_pointer - stack_base);
}
static int64_t host_key_scan(int64_t *a) {
    guest_host_key_scan_calls++;
    int64_t ch = 0, sc = 0;
    int64_t scan[4] = {(int64_t)(uintptr_t)&ch, (int64_t)(uintptr_t)&sc,
                       1ll << 2, 0};
    int64_t found = host_message_scan(scan) == 2;
    if (a[0]) *(int64_t *)(uintptr_t)a[0] = ch;
    if (a[1]) *(int64_t *)(uintptr_t)a[1] = sc;
    if (found && a[2]) {
        int64_t key[2] = {ch, sc};
        host_put_key(key);
    }
    return found;
}
static int64_t host_key_get(int64_t *a) {
    guest_host_key_get_calls++;
    if (a[2])
        zc_fail("KeyGet raw cursor is not implemented");
    /* Emitted source may wait for a key, as MessageGet already does. Keep
     * the non-switching compile phase and executive callback protected. */
    if (guest_task_exe_active ||
        (guest_job_call_active && guest_current == GUEST_EXECUTIVE))
        zc_fail("KeyGet during compilation or executive callback is unsupported");
    struct guest_fiber *self = &guest_fibers[guest_current];
    *guest_flags(self) &= ~GUEST_IDLE;
    int64_t ch = 0, sc = 0;
    int64_t scan[3] = {(int64_t)(uintptr_t)&ch, (int64_t)(uintptr_t)&sc, 0};
    for (;;) {
        if (host_key_scan(scan)) {
            *guest_flags(self) &= ~GUEST_IDLE;
            break;
        }
        self->wait_target = self->words;
        self->wait_slot = &self->wait_target;
        self->wait_kind = GUEST_WAIT_KEY;
        /* Stock KeyGet parks the terminal while it waits for input. Publish
         * TASKf_IDLE so User()->TaskWait can return once the prompt is ready,
         * then clear it when this task is scheduled to check for a key. */
        *guest_flags(self) |= GUEST_IDLE;
        self->key_wait_active = 1;
        (void)host_task_yield(NULL);
        self->key_wait_active = 0;
        self->wait_kind = GUEST_WAIT_NONE;
        *guest_flags(self) &= ~GUEST_IDLE;
        __asm__ volatile("yield");
    }
    if (a[0]) *(int64_t *)(uintptr_t)a[0] = sc;
    if (a[1]) {
        int64_t key[2] = {ch, sc};
        host_put_key(key);
    }
    return ch;
}
static int64_t host_message_get(int64_t *a) {
    void *task = a[3] ? (void *)(uintptr_t)a[3] : guest_fibers[guest_current].words;
    struct guest_fiber *server = find_guest_task(task);
    int device_key_wait = key_reader && task == guest_fibers[guest_current].words &&
        ((uint64_t)a[2] & ((1ull << 2) | (1ull << 3)));
    if (!server)
        zc_fail("message target unavailable");
    *guest_flags(server) &= ~GUEST_IDLE;
    for (;;) {
        int64_t code = host_message_scan(a);
        if (code) {
            *guest_flags(server) &= ~GUEST_IDLE;
            return code;
        }
        *guest_flags(server) |= GUEST_IDLE;
        struct guest_fiber *self = &guest_fibers[guest_current];
        self->wait_target = task;
        self->wait_slot = &self->wait_target;
        self->wait_kind = GUEST_WAIT_MESSAGE;
        if (!guest_current && !next_guest(0) && !device_key_wait)
            zc_fail("message wait cannot progress");
        self->key_wait_active = device_key_wait;
        host_task_yield(NULL);
        self->key_wait_active = 0;
        self->wait_kind = GUEST_WAIT_NONE;
        if (device_key_wait)
            __asm__ volatile("yield");
        server = find_guest_task(task);
        if (!server)
            zc_fail("message target ended while waiting");
    }
}
static int64_t host_message_get_timeout(int64_t *a) {
    void *task = a[3] ? (void *)(uintptr_t)a[3]
                      : guest_fibers[guest_current].words;
    struct guest_fiber *server = find_guest_task(task);
    int64_t timeout_ms = a[4];
    int device_key_wait = key_reader && task == guest_fibers[guest_current].words &&
        ((uint64_t)a[2] & ((1ull << 2) | (1ull << 3)));
    if (!server)
        zc_fail("message target unavailable");
    if (timeout_ms < 0)
        zc_fail("MessageGetTimeout requires a nonnegative timeout");
    struct guest_fiber *self = &guest_fibers[guest_current];
    self->wait_target = task;
    self->wait_slot = &self->wait_target;
    self->wait_deadline = deadline_after_milliseconds((uint64_t)timeout_ms);
    for (;;) {
        *guest_flags(server) &= ~GUEST_IDLE;
        int64_t code = host_message_scan(a);
        if (code) {
            *guest_flags(server) &= ~GUEST_IDLE;
            self->wait_kind = GUEST_WAIT_NONE;
            self->key_wait_active = 0;
            return code;
        }
        *guest_flags(server) |= GUEST_IDLE;
        if ((int64_t)(counter_now() - self->wait_deadline) >= 0) {
            self->wait_kind = GUEST_WAIT_NONE;
            self->key_wait_active = 0;
            return 0;
        }
        self->wait_kind = GUEST_WAIT_MESSAGE_TIMEOUT;
        self->key_wait_active = device_key_wait;
        if (!guest_current && !next_guest(0) && !guest_timer_pending() &&
            !device_key_wait)
            zc_fail("timed message wait cannot progress");
        (void)host_task_yield(NULL);
        self->key_wait_active = 0;
        server = find_guest_task(task);
        if (!server) {
            self->wait_kind = GUEST_WAIT_NONE;
            zc_fail("message target ended while waiting");
        }
    }
}
static int64_t host_flush_messages(int64_t *a) {
    int64_t scan[4] = {0, 0, ~1ll, a[0]};
    int64_t count = 0;
    while (host_message_scan(scan))
        count++;
    return count;
}
static int64_t host_message_post_wait(int64_t *a) {
    host_message_post(a);
    int64_t wait[2] = {a[0], 0};
    return host_task_wait(wait);
}
static int64_t host_message_self(int64_t *a) {
    int64_t post[5] = {(int64_t)(uintptr_t)guest_fibers[guest_current].words,
                       a[0], a[1], a[2], a[3]};
    return host_message_post(post);
}
static int64_t host_mouse_set(int64_t *a) {
    if (!guest_task_bound || guest_current >= GUEST_TASKS || !Fs || !Fs->hash_table)
        return 0;
    /* Match MouseSet's omitted/out-of-range arguments: retain the current
     * position, wheel and button state. The previous host shim substituted
     * the screen center for omitted coordinates and ignored button changes,
     * which broke InSetMouse and other scripted pointer interactions. */
    CHashGlblVar *global = (CHashGlblVar *)HashFind("mouse", Fs->hash_table,
                                                    HTT_GLBL_VAR, 1);
    if (!global || !global->data_addr || !global->var_class)
        return 0;
    uint8_t *mouse = global->data_addr;
    CHashClass *cls = global->var_class;
    int64_t old_x, old_y, old_z, old_l, old_r;
    if (!guest_member_path_i64(mouse, cls, "pos", "x", &old_x) ||
        !guest_member_path_i64(mouse, cls, "pos", "y", &old_y) ||
        !guest_member_path_i64(mouse, cls, "pos", "z", &old_z) ||
        !guest_load_i64_member(mouse, cls, guest_class_member(cls, "lb"), &old_l) ||
        !guest_load_i64_member(mouse, cls, guest_class_member(cls, "rb"), &old_r))
        return 0;
    int64_t width = 800, height = 600;
    int64_t configured_width = 0, configured_height = 0;
    if (guest_global_i64(Fs->hash_table, "sys_framebuffer_width", &configured_width) &&
        configured_width > 0)
        width = configured_width;
    if (guest_global_i64(Fs->hash_table, "sys_framebuffer_height", &configured_height) &&
        configured_height > 0)
        height = configured_height;
    int64_t x = a[0], y = a[1], z = a[2];
    int64_t l = a[3], r = a[4];
    if (x < 0 || x >= width) x = old_x;
    if (y < 0 || y >= height) y = old_y;
    if (z == INT64_MAX) z = old_z;
    if (l != 0 && l != 1) l = old_l;
    if (r != 0 && r != 1) r = old_r;

    double scale_x = 1.0, scale_y = 1.0, scale_z = 1.0;
    int64_t offset_x = 0, offset_y = 0, offset_z = 0;
    (void)guest_member_path_f64(mouse, cls, "scale", "x", &scale_x);
    (void)guest_member_path_f64(mouse, cls, "scale", "y", &scale_y);
    (void)guest_member_path_f64(mouse, cls, "scale", "z", &scale_z);
    (void)guest_member_path_i64(mouse, cls, "offset", "x", &offset_x);
    (void)guest_member_path_i64(mouse, cls, "offset", "y", &offset_y);
    (void)guest_member_path_i64(mouse, cls, "offset", "z", &offset_z);
    if (!(scale_x > 0.0 && scale_x <= 64.0)) scale_x = 1.0;
    if (!(scale_y > 0.0 && scale_y <= 64.0)) scale_y = 1.0;
    if (!(scale_z > 0.0 && scale_z <= 64.0)) scale_z = 1.0;
    int64_t presnap_x = (int64_t)(scale_x * x) + offset_x;
    int64_t presnap_y = (int64_t)(scale_y * y) + offset_y;
    int64_t presnap_z = (int64_t)(scale_z * z) + offset_z;
    int64_t pos_x = presnap_x, pos_y = presnap_y, pos_z = presnap_z;
    int64_t snap = 0;
    CHashGlblVar *grid = (CHashGlblVar *)HashFind("mouse_grid", Fs->hash_table,
                                                  HTT_GLBL_VAR, 1);
    if (grid && grid->data_addr && grid->var_class) {
        CMemberLst *snap_member = guest_class_member(grid->var_class, "snap");
        (void)guest_load_i64_member(grid->data_addr, grid->var_class, snap_member, &snap);
        if (snap) {
            int64_t gx = 8, gy = 8, gz = 8, gox = 0, goy = 0, goz = 0;
            (void)guest_load_i64_member(grid->data_addr, grid->var_class,
                                        guest_class_member(grid->var_class, "x"), &gx);
            (void)guest_load_i64_member(grid->data_addr, grid->var_class,
                                        guest_class_member(grid->var_class, "y"), &gy);
            (void)guest_load_i64_member(grid->data_addr, grid->var_class,
                                        guest_class_member(grid->var_class, "z"), &gz);
            (void)guest_load_i64_member(grid->data_addr, grid->var_class,
                                        guest_class_member(grid->var_class, "x_offset"), &gox);
            (void)guest_load_i64_member(grid->data_addr, grid->var_class,
                                        guest_class_member(grid->var_class, "y_offset"), &goy);
            (void)guest_load_i64_member(grid->data_addr, grid->var_class,
                                        guest_class_member(grid->var_class, "z_offset"), &goz);
            if (gx) pos_x = (int64_t)(presnap_x / (double)gx) * gx + gox;
            if (gy) pos_y = (int64_t)(presnap_y / (double)gy) * gy + goy;
            if (gz) pos_z = (int64_t)(presnap_z / (double)gz) * gz + goz;
        }
    }
    if (width > 0) { if (pos_x < 0) pos_x = 0; if (pos_x >= width) pos_x = width - 1; }
    if (height > 0) { if (pos_y < 0) pos_y = 0; if (pos_y >= height) pos_y = height - 1; }
    if (!guest_member_path_store_i64(mouse, cls, "presnap", "x", presnap_x) ||
        !guest_member_path_store_i64(mouse, cls, "presnap", "y", presnap_y) ||
        !guest_member_path_store_i64(mouse, cls, "presnap", "z", presnap_z) ||
        !guest_member_path_store_i64(mouse, cls, "pos", "x", pos_x) ||
        !guest_member_path_store_i64(mouse, cls, "pos", "y", pos_y) ||
        !guest_member_path_store_i64(mouse, cls, "pos", "z", pos_z) ||
        !guest_store_i64_member(mouse, cls, guest_class_member(cls, "lb"), l) ||
        !guest_store_i64_member(mouse, cls, guest_class_member(cls, "rb"), r))
        return 0;
    CMemberLst *pos = guest_class_member(cls, "pos");
    CMemberLst *pos_text = guest_class_member(cls, "pos_text");
    if (pos && pos_text && pos->member_class && pos_text->member_class &&
        pos->off >= 0 && pos_text->off >= 0 &&
        pos->off <= cls->sz - pos->member_class->sz &&
        pos_text->off <= cls->sz - pos_text->member_class->sz) {
        uint8_t *pt = mouse + pos_text->off;
        (void)guest_store_i64_member(pt, pos_text->member_class,
                                     guest_class_member(pos_text->member_class, "x"), pos_x / 8);
        (void)guest_store_i64_member(pt, pos_text->member_class,
                                     guest_class_member(pos_text->member_class, "y"), pos_y / 16);
    }
    int64_t button_bits = 0;
    CHashGlblVar *kbd = (CHashGlblVar *)HashFind("kbd", Fs->hash_table,
                                                 HTT_GLBL_VAR, 1);
    CMemberLst *scan = kbd && kbd->var_class
        ? guest_class_member(kbd->var_class, "scan_code") : NULL;
    if (kbd && kbd->data_addr && scan)
        (void)guest_load_i64_member(kbd->data_addr, kbd->var_class, scan, &button_bits);
    button_bits = l ? (button_bits | (1ll << 16)) : (button_bits & ~(1ll << 16));
    button_bits = r ? (button_bits | (1ll << 17)) : (button_bits & ~(1ll << 17));
    if (kbd && kbd->data_addr && scan)
        (void)guest_store_i64_member(kbd->data_addr, kbd->var_class, scan, button_bits);

    struct guest_fiber *fiber = &guest_fibers[guest_current];
    void *task = fiber->words;
    int64_t rel_x = x, rel_y = y;
    if (guest_win_left_off >= 0 && guest_win_top_off >= 0) {
        rel_x -= *(int64_t *)((uint8_t *)task + guest_win_left_off);
        rel_y -= *(int64_t *)((uint8_t *)task + guest_win_top_off);
    }
    if (pos_x != old_x || pos_y != old_y)
        (void)post_guest_message(task, NULL, GUEST_MESSAGE_MS_MOVE,
                                 rel_x + pos_x - x, rel_y + pos_y - y, 0);
    if (l != old_l)
        (void)post_guest_message(task, NULL, l ? GUEST_MESSAGE_MS_L_DOWN
                                               : GUEST_MESSAGE_MS_L_UP,
                                 rel_x + pos_x - x, rel_y + pos_y - y, 0);
    if (r != old_r)
        (void)post_guest_message(task, NULL, r ? GUEST_MESSAGE_MS_R_DOWN
                                               : GUEST_MESSAGE_MS_R_UP,
                                 rel_x + pos_x - x, rel_y + pos_y - y, 0);
    return 0;
}
struct dispatch_scope {
    struct guest_unwind unwind;
    int compiling, callbacks, source_jobs;
};
static void dispatch_scope_cleanup(struct guest_unwind *scope) {
    struct dispatch_scope *dispatch = (struct dispatch_scope *)scope;
    guest_task_exe_active = dispatch->compiling;
    guest_job_call_active = dispatch->callbacks;
    guest_fibers[guest_current].source_job_active = dispatch->source_jobs;
    guest_unwind_flags(scope);
}
static void dispatch_scope_enter(struct dispatch_scope *dispatch, jmp_buf *landing) {
    dispatch->compiling = guest_task_exe_active;
    dispatch->callbacks = guest_job_call_active;
    dispatch->source_jobs = guest_fibers[guest_current].source_job_active;
    guest_unwind_enter(&dispatch->unwind, dispatch_scope_cleanup, landing);
}
static void guest_input_filter_loop(void) {
    struct guest_fiber *filter = &guest_fibers[guest_current];
    struct guest_job *head = guest_job_head(filter);
    for (unsigned handled = 0; handled < GUEST_JOBS_MAX; handled++) {
        /* Upstream InputFilterTask runs JobsHandler before looking for the
         * next text job. Keep routed key messages with the parent so they
         * cannot block a queued executable job in this bounded filter. */
        struct guest_job *job = head->next;
        if (job == head)
            break;
        if (job->job_code == GUEST_JOBT_MESSAGE) {
            void *parent_task = *(void **)((unsigned char *)filter->words + guest_parent_off);
            struct guest_fiber *parent = find_guest_task(parent_task);
            if (!parent)
                break;
            guest_job_unlink(job);
            job->ctrl = (unsigned char *)parent->words + guest_server_ctrl_off;
            guest_job_insert(guest_job_head(parent), job);
            *guest_flags(parent) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
            continue;
        }
        if (job->job_code != GUEST_JOBT_TEXT_INPUT) {
            int64_t args[2] = {0, 0};
            if (!host_jobs_handler(args))
                break;
            continue;
        }
        guest_job_unlink(job);
        *guest_flags(filter) &= ~GUEST_IDLE;
        struct guest_active_job active = {filter->active_jobs, job};
        filter->active_jobs = &active;
        struct dispatch_scope dispatch;
        jmp_buf landing;
        dispatch_scope_enter(&dispatch, &landing);
        int raised = setjmp(landing);
        if (!raised) {
            filter->source_job_active++;
            guest_task_exe_active = 1;
            (void)execute_source_result("<TaskText>", job->aux_str, 1, 1);
        }
        guest_unwind_leave(&dispatch.unwind);
        if (raised)
            guest_unwind_handled(&dispatch.unwind, dispatch.unwind.exception);
        filter->active_jobs = active.previous;
        guest_job_delete(job);
    }
}
static int64_t host_task_text(int64_t *a) {
    void *server_task = (void *)(uintptr_t)a[0];
    struct guest_fiber *server = find_guest_task(server_task);
    void *master = (void *)(uintptr_t)a[1];
    const char *source = (const char *)(uintptr_t)a[2];
    uint64_t flags = (uint64_t)a[3];
    /* The synthetic filter supports one server link; other job modes still
     * require the upstream input/Doc runtime. */
    if (!server || server->entry_kind == GUEST_ENTRY_INPUT_FILTER || !source ||
        (*(void **)((unsigned char *)server->words + guest_popup_off) &&
         !(*guest_flags(server) & GUEST_FILTER_INPUT)) ||
        (master && !valid_guest_task(master)) ||
        (flags & ~(uint64_t)GUEST_JOBF_HIGHEST_PRIORITY) ||
        dispatch_blocks_current())
        return 0;
    size_t length = 0;
    while (length <= 4096 && source[length])
        length++;
    if (length > 4096)
        zc_fail("TaskText text exceeds 4096 bytes");
    if (guest_job_count == GUEST_JOBS_MAX)
        zc_fail("guest job queue full");
    /* Pinned TaskText copies data before waiting for an old filter. The
     * source pointer may refer to memory owned by that filter. */
    struct guest_job *job = __AIWNIOS_CAlloc(sizeof(*job), &data_heap);
    char *copy = __AIWNIOS_CAlloc(length + 1, &data_heap);
    memcpy(copy, source, length);
    job->job_code = GUEST_JOBT_TEXT_INPUT;
    job->flags = (int64_t)flags;
    job->aux_str = copy;
    job->master_task = master;
    /* Reserve this job before TaskWait can dispatch and change the queue. */
    guest_job_track(job);
    void *filter_task = *(void **)((unsigned char *)server->words + guest_next_filter_off);
    if ((flags & GUEST_JOBF_HIGHEST_PRIORITY) && filter_task != server_task) {
        int64_t wait[2] = {(int64_t)(uintptr_t)server_task, 0};
        (void)host_task_wait(wait);
        server = find_guest_task(server_task);
        if (!server) {
            guest_job_delete(job);
            return 0;
        }
        filter_task = *(void **)((unsigned char *)server->words + guest_next_filter_off);
        if (filter_task != server_task) {
            /* A live idle filter needs the upstream multi-filter ring. */
            guest_job_delete(job);
            return 0;
        }
    }
    struct guest_fiber *filter;
    if (filter_task == server->words) {
        filter = new_guest_fiber(NULL, NULL, server->words, "Input Filter",
                                 GUEST_ENTRY_INPUT_FILTER, GUEST_STACK_BYTES);
        if (!filter) {
            guest_job_delete(job);
            return 0;
        }
        *(void **)((unsigned char *)server->words + guest_input_filter_off) = filter->words;
        *(void **)((unsigned char *)server->words + guest_next_filter_off) = filter->words;
        *(void **)((unsigned char *)filter->words + guest_input_filter_off) = server->words;
        *(void **)((unsigned char *)filter->words + guest_next_filter_off) = server->words;
        *guest_flags(server) |= GUEST_FILTER_INPUT;
        *guest_flags(filter) |= GUEST_INPUT_FILTER_TASK;
    } else {
        filter = find_guest_task(filter_task);
        if (!filter || filter->entry_kind != GUEST_ENTRY_INPUT_FILTER ||
            *(void **)((unsigned char *)filter->words + guest_parent_off) != server_task) {
            guest_job_delete(job);
            return 0;
        }
    }
    job->ctrl = (unsigned char *)filter->words + guest_server_ctrl_off;
    guest_job_insert(guest_job_head(filter), job);
    *guest_flags(filter) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
    return (int64_t)(uintptr_t)job;
}
static int64_t host_task_exe_mode(int64_t *a, int system_request) {
    struct guest_fiber *server = find_guest_task((void *)(uintptr_t)a[0]);
    void *master = (void *)(uintptr_t)a[1];
    const char *source = (const char *)(uintptr_t)a[2];
    uint64_t flags = (uint64_t)a[3];
    if (!server || !source ||
        (!(system_request && (server == &guest_fibers[0] ||
                             server == &guest_fibers[GUEST_SYSTEM])) &&
         *(void **)((unsigned char *)server->words + guest_popup_off) &&
         !(*guest_flags(server) & GUEST_FILTER_INPUT)) ||
        (master && !valid_guest_task(master)) ||
        (flags & ~(uint64_t)(GUEST_JOBF_WAKE_MASTER |
                             GUEST_JOBF_FOCUS_MASTER |
                             GUEST_JOBF_EXIT_ON_COMPLETE |
                             GUEST_JOBF_FREE_ON_COMPLETE)) ||
        ((flags & GUEST_JOBF_WAKE_MASTER) &&
         (master != guest_fibers[guest_current].words || master == server->words)) ||
        ((flags & GUEST_JOBF_EXIT_ON_COMPLETE) &&
         (server == &guest_fibers[0] || server == &guest_fibers[GUEST_SYSTEM])))
        return 0;
    size_t length = 0;
    while (length <= 4096 && source[length])
        length++;
    if (length > 4096)
        zc_fail("TaskExe text exceeds 4096 bytes");
    if (guest_job_count == GUEST_JOBS_MAX)
        zc_fail("guest job queue full");
    struct guest_job *job = __AIWNIOS_CAlloc(sizeof(*job), &data_heap);
    char *copy = __AIWNIOS_CAlloc(length + 1, &data_heap);
    memcpy(copy, source, length);
    job->ctrl = (unsigned char *)server->words + guest_server_ctrl_off;
    job->job_code = GUEST_JOBT_EXE_STR;
    job->flags = (int64_t)(flags | (system_request ? GUEST_JOBF_SYSTEM_REQUEST : 0));
    job->aux_str = copy;
    job->master_task = master;
    guest_job_insert(guest_job_head(server), job);
    guest_job_track(job);
    *guest_flags(server) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
    if (flags & GUEST_JOBF_WAKE_MASTER) {
        struct guest_fiber *self = &guest_fibers[guest_current];
        self->wait_target = job;
        (void)guest_wait(GUEST_WAIT_JOB, &self->wait_target, 0);
    }
    return (int64_t)(uintptr_t)job;
}
static int64_t host_task_exe(int64_t *a) {
    return host_task_exe_mode(a, 0);
}
static int64_t host_job_queue(int64_t *a) {
    void *callback = (void *)(uintptr_t)a[0];
    uint64_t flags = (uint64_t)a[3];
    int spawn = a[4] == GUEST_JOBT_SPAWN_TASK;
    void *parent = a[6] ? (void *)(uintptr_t)a[6] : guest_fibers[0].words;
    struct guest_fiber *submitter = &guest_fibers[guest_current];
    CHeapCtrl *callback_owner = code_owner(callback);
    int frame_task_callback = guest_task_frame_active && guest_current == 0 &&
        code_owner_is_live_task(callback_owner);
    int task_owned_callback = guest_task_bound && guest_current != GUEST_EXECUTIVE &&
        guest_current != GUEST_SYSTEM &&
        callback_owner != &code_heap &&
        (code_lives_with_parent(callback, submitter->words) || frame_task_callback);
    /* DrawIt callbacks may be queued while the root owns a borrowed frame
     * stack. That stack cannot yield to the executive, so run a live task's
     * callback inline and publish its result before JobQueue returns. */
    if (!guest_task_bound ||
        (code_owner(callback) != &code_heap && !task_owned_callback) || a[2] != 0 ||
        (spawn ? (flags != GUEST_JOBF_ADD_TO_QUE || a[7] < 0 ||
                  (uint64_t)a[7] > GUEST_STACK_MAX_BYTES ||
                  !valid_guest_task(parent))
               : (a[4] != GUEST_JOBT_CALL ||
                  (flags & ~(uint64_t)GUEST_JOBF_FREE_ON_COMPLETE) ||
                  a[5] || a[6] || a[7])))
        return 0;
    size_t name_len = 0;
    const char *name = (const char *)(uintptr_t)a[5];
    if (spawn && name) {
        while (name_len <= 4096 && name[name_len])
            name_len++;
        if (name_len > 4096)
            zc_fail("SpawnQueue name exceeds 4096 bytes");
    }
    if (guest_job_count == GUEST_JOBS_MAX)
        zc_fail("guest job queue full");
    struct guest_fiber *server = ensure_guest_executive();
    struct guest_job *job = __AIWNIOS_CAlloc(sizeof(*job), &data_heap);
    job->ctrl = (unsigned char *)server->words + guest_server_ctrl_off;
    job->job_code = a[4];
    job->flags = (int64_t)flags;
    job->addr = callback;
    job->fun_arg = (void *)(uintptr_t)a[1];
    if (task_owned_callback)
        job->master_task = submitter->words;
    if (frame_task_callback) {
        job->flags |= GUEST_JOBF_DISPATCHED;
        int call_active = guest_job_call_active;
        guest_job_call_active = 1;
        job->res = FFI_CALL_TOS_1(job->addr, (int64_t)(uintptr_t)job->fun_arg);
        guest_job_call_active = call_active;
        job->flags |= GUEST_JOBF_DONE;
        if (job->flags & GUEST_JOBF_FREE_ON_COMPLETE)
            guest_job_delete(job);
        else
            guest_job_insert(guest_done_head(submitter), job);
        return (int64_t)(uintptr_t)job;
    }
    if (spawn) {
        if (name) {
            job->aux_str = __AIWNIOS_CAlloc(name_len + 1, &data_heap);
            memcpy(job->aux_str, name, name_len);
        }
        job->aux1 = (int64_t)(uintptr_t)parent;
        job->aux2 = a[7]; /* SpawnQueue's stack_size travels in CJob.aux2. */
    }
    guest_job_insert(guest_job_head(server), job);
    guest_job_track(job);
    *guest_flags(server) &= ~(GUEST_IDLE | GUEST_AWAITING_MESSAGE);
    return (int64_t)(uintptr_t)job;
}
static int64_t host_spawn_queue(int64_t *a) {
    if (guest_current == GUEST_EXECUTIVE)
        return 0; /* Waiting on this executive would deadlock. */
    int64_t queued[8] = {a[0], a[1], a[3], a[6], GUEST_JOBT_SPAWN_TASK,
                         a[2], a[4], a[5]};
    struct guest_job *job = (void *)(uintptr_t)host_job_queue(queued);
    if (!job)
        return 0;
    struct guest_fiber *self = &guest_fibers[guest_current];
    self->wait_target = job;
    *guest_flags(self) |= GUEST_IDLE;
    (void)guest_wait(GUEST_WAIT_JOB, &self->wait_target, 0);
    *guest_flags(self) &= ~GUEST_IDLE;
    job = guest_job_find(job);
    if (!job || !(job->flags & GUEST_JOBF_DONE))
        zc_fail("SpawnQueue request ended before completion");
    void *created = job->spawned_task;
    guest_job_unlink(job);
    guest_job_delete(job);
    return (int64_t)(uintptr_t)created;
}
static int64_t host_job_res_scan(int64_t *a) {
    void *request = (void *)(uintptr_t)a[0];
    struct guest_job *job = NULL;
    if (request) {
        job = guest_job_find(request);
        if (job && !(job->flags & GUEST_JOBF_DONE))
            job = NULL;
    } else {
        struct guest_job *head = guest_done_head(&guest_fibers[guest_current]);
        if (head->next != head)
            job = head->next;
    }
    if (!job) {
        if (a[1]) *(int64_t *)(uintptr_t)a[1] = 0;
        return 0;
    }
    int64_t result = job->res;
    guest_job_unlink(job);
    guest_job_delete(job);
    if (a[1]) *(int64_t *)(uintptr_t)a[1] = result;
    return 1;
}
static int64_t host_job_res_get(int64_t *a) {
    void *request = (void *)(uintptr_t)a[0];
    struct guest_fiber *self = &guest_fibers[guest_current];
    for (;;) {
        struct guest_job *job = request ? guest_job_find(request) : NULL;
        struct guest_job *head = guest_done_head(self);
        if (request ? (job && (job->flags & GUEST_JOBF_DONE)) : head->next != head)
            break;
        if (request && !job)
            zc_fail("job request ended before completion");
        if (guest_current == GUEST_EXECUTIVE)
            zc_fail("executive cannot wait for its own job");
        self->wait_target = request;
        self->wait_kind = GUEST_WAIT_JOB;
        if (!guest_current && !next_guest(0)) {
            if (!guest_timer_pending() && !focused_key_wait_pending())
                zc_fail("job wait cannot progress");
            __asm__ volatile("yield");
        }
        host_task_yield(NULL);
        self->wait_kind = GUEST_WAIT_NONE;
    }
    int64_t result = 0;
    int64_t scan[2] = {(int64_t)(uintptr_t)request, (int64_t)(uintptr_t)&result};
    if (!host_job_res_scan(scan))
        zc_fail("job result vanished");
    return result;
}
static int64_t host_jobs_handler_mode(int64_t *a, int system_only) {
    void *task = a[1] ? (void *)(uintptr_t)a[1] : guest_fibers[guest_current].words;
    if (task != guest_fibers[guest_current].words)
        zc_fail("JobsHandler requires the current task");
    if ((guest_task_exe_active &&
         !(system_only && guest_current == GUEST_SYSTEM)) ||
        (guest_job_call_active && guest_current == GUEST_EXECUTIVE))
        zc_fail("job dispatch during compilation or executive callback is unsupported");
    struct guest_fiber *server = &guest_fibers[guest_current];
    unsigned depth = 0;
    for (struct guest_active_job *active = server->active_jobs; active;
         active = active->previous)
        if (++depth == GUEST_JOB_DEPTH_MAX)
            zc_fail("nested job dispatch depth exceeded");
    struct guest_job *head = guest_job_head(server);
    int64_t count = 0;
    while (head->next != head) {
        struct guest_job *job = head->next;
        /* Nested system requests bypass unrelated jobs/messages while their
         * enclosing source body yields. Normal server dispatch keeps FIFO.
         * Root-only sessions retain their UI-message bypass for Sys. */
        if (system_only || (server == &guest_fibers[0] &&
                            job->job_code == GUEST_JOBT_MESSAGE)) {
            while (job != head && !(job->flags & GUEST_JOBF_SYSTEM_REQUEST))
                job = job->next;
            if (job == head)
                break;
        }
        if (job->job_code != GUEST_JOBT_EXE_STR && job->job_code != GUEST_JOBT_CALL &&
            job->job_code != GUEST_JOBT_SPAWN_TASK)
            break;
        if (count == GUEST_JOBS_MAX)
            zc_fail("JobsHandler dispatch budget exceeded");
        guest_job_unlink(job);
        struct guest_active_job active = {server->active_jobs, job};
        server->active_jobs = &active;
        job->flags |= GUEST_JOBF_DISPATCHED;
        *guest_flags(server) &= ~GUEST_IDLE;
        struct dispatch_scope dispatch;
        jmp_buf landing;
        dispatch_scope_enter(&dispatch, &landing);
        int task_exe_active_before = guest_task_exe_active;
        unsigned source_job_active_before = server->source_job_active;
        int raised = setjmp(landing);
        int service_exit = server == &guest_fibers[GUEST_SYSTEM] &&
                           (job->flags & GUEST_JOBF_EXIT_ON_COMPLETE);
        if (raised || service_exit) {
            job->res = 0;
        } else if (job->job_code == GUEST_JOBT_EXE_STR) {
            server->source_job_active++;
            guest_task_exe_active = 1;
            job->res = execute_source_result("<TaskExe>", job->aux_str, 1, 1);
            guest_task_exe_active = 0;
            server->source_job_active--;
        } else if (job->job_code == GUEST_JOBT_CALL) {
            guest_job_call_active = 1;
            job->res = FFI_CALL_TOS_1(job->addr, (int64_t)(uintptr_t)job->fun_arg);
            guest_job_call_active = 0;
        } else {
            struct guest_fiber *child = valid_guest_task((void *)(uintptr_t)job->aux1)
                ? new_guest_fiber(job->addr, job->fun_arg,
                    (void *)(uintptr_t)job->aux1,
                    job->aux_str ? job->aux_str : "Unnamed", GUEST_ENTRY_SPAWN,
                    job->aux2 ? (size_t)job->aux2 : GUEST_STACK_BYTES)
                : NULL;
            job->spawned_task = child ? child->words : NULL;
        }
        /* A source job may call Sys recursively on the dedicated System
         * task. Its nested request has its own dispatch scope, so restore the
         * enclosing job's state after a normal return or exception unwind. */
        guest_task_exe_active = task_exe_active_before;
        server->source_job_active = source_job_active_before;
        guest_unwind_leave(&dispatch.unwind);
        if (raised)
            guest_unwind_handled(&dispatch.unwind, dispatch.unwind.exception);
        server->active_jobs = active.previous;
        int exit_on_complete = !!(job->flags & GUEST_JOBF_EXIT_ON_COMPLETE);
        struct guest_fiber *master = find_guest_task(job->master_task);
        /* Pinned JobRunOne restores focus after dispatch, unless the master
         * has WIf_SELF_FOCUS set in win_inhibit. */
        if (master && (job->flags & GUEST_JOBF_FOCUS_MASTER) &&
            !(*(uint32_t *)((unsigned char *)master->words + guest_win_inhibit_off) & 1u)) {
            struct guest_fiber *old_focus = find_guest_task(guest_focus_task);
            if (guest_focus_task != master->words) {
                fprintf(stderr, "guest_focus_mutation site=JobRunOne old=%s/%ld new=%s/%ld flags=0x%08x\n",
                    old_focus ? (const char *)((unsigned char *)old_focus->words + guest_name_off) : "none",
                    old_focus ? (long)(old_focus - guest_fibers) : -1L,
                    (const char *)((unsigned char *)master->words + guest_name_off),
                    (long)(master - guest_fibers), job->flags);
            }
            guest_focus_task = master->words;
        }
        /* Pinned TaskExe suspends its master for WAKE_MASTER. Native
         * TaskExe waits on the job instead; completing either form must
         * make that same master runnable again. */
        if (master && (job->flags & GUEST_JOBF_WAKE_MASTER))
            *guest_flags(master) &= ~GUEST_SUSPENDED;
        if ((job->flags & GUEST_JOBF_FREE_ON_COMPLETE) ||
            (job->master_task && !master)) {
            guest_job_delete(job);
        } else {
            struct guest_fiber *owner = master ? master : server;
            job->flags |= GUEST_JOBF_DONE;
            guest_job_insert(guest_done_head(owner), job);
        }
        count++;
        if (exit_on_complete && !service_exit)
            end_guest_current(0);
    }
    return count;
}
static int64_t host_jobs_handler(int64_t *a) {
    return host_jobs_handler_mode(a, 0);
}
static int64_t host_server_jobs_handler(int64_t *a) {
    struct guest_unwind flags;
    guest_unwind_enter(&flags, guest_unwind_flags, NULL);
    (void)host_rflags_set(a);
    int64_t args[2] = {a[0], 0};
    int64_t result = host_jobs_handler_mode(args, 0);
    guest_unwind_leave(&flags);
    return result;
}
static void guest_executive_loop(void) {
    for (;;) {
        int64_t args[2] = {0, 0};
        (void)host_jobs_handler(args);
        struct guest_fiber *self = &guest_fibers[guest_current];
        *guest_flags(self) |= GUEST_IDLE | GUEST_AWAITING_MESSAGE;
        self->wait_target = self->words;
        self->wait_slot = &self->wait_target;
        self->wait_kind = GUEST_WAIT_SERVER;
        (void)host_task_yield(NULL);
        self->wait_kind = GUEST_WAIT_NONE;
    }
}
static int64_t host_task_run(int64_t *a) {
    (void)a;
    if (!guest_task_bound || guest_current)
        return -1;
    unsigned before = guest_completed;
    for (;;) {
        unsigned next = next_guest(0);
        if (!next) {
            if (guest_timer_pending()) {
                __asm__ volatile("yield");
                continue;
            }
            for (unsigned i = 1; i < GUEST_APP_TASKS; i++)
                if (guest_fibers[i].state == GUEST_RUNNABLE)
                    return -2; /* Live tasks are suspended or waiting. */
            return (int64_t)(guest_completed - before);
        }
        host_task_yield(NULL);
    }
}
static int64_t host_task_result(int64_t *a) {
    unsigned i = (unsigned)a[0];
    if (a[0] <= 0 || i >= GUEST_TASKS || guest_fibers[i].state != GUEST_DONE)
        return -1;
    return guest_fibers[i].result;
}
static unsigned char *bit_byte(int64_t *a) {
    return (unsigned char *)(uintptr_t)a[0] + (a[1] >> 3);
}
static int64_t host_bt(int64_t *a) {
    unsigned char mask = (unsigned char)(1u << ((uint64_t)a[1] & 7));
    return !!(__atomic_load_n(bit_byte(a), __ATOMIC_SEQ_CST) & mask);
}
static int64_t host_lbts(int64_t *a) {
    unsigned char mask = (unsigned char)(1u << ((uint64_t)a[1] & 7));
    unsigned char *byte = bit_byte(a);
    int64_t was_set = !!(__atomic_fetch_or(byte, mask, __ATOMIC_SEQ_CST) & mask);
    if (stock_startos_probe_trace && guest_task_bound && guest_current == 1 &&
        (uintptr_t)a[0] == (uintptr_t)(guest_sys_semas + 8 * GUEST_SEMA_STRIDE) &&
        a[1] == 0 && stock_startos_pump_sema_trace_count < 64) {
        char breadcrumb[128];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: task1 LBts refresh-sema was=%lld now=%u\n",
                 (long long)was_set, !!(*byte & mask));
        zc_output(breadcrumb);
        stock_startos_pump_sema_trace_count++;
    }
    if (stock_startos_probe_trace && guest_task_bound && guest_current == 1 &&
        (uintptr_t)a[0] == (uintptr_t)(guest_sys_semas + 18 * GUEST_SEMA_STRIDE) &&
        a[1] == 0 && stock_startos_pump_sema_trace_count < 64) {
        char breadcrumb[160];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: task1 LBts pump-sema was=%lld now=%u\n",
                 (long long)was_set, !!(*byte & mask));
        zc_output(breadcrumb);
        stock_startos_pump_sema_trace_count++;
    }
    return was_set;
}
static int64_t host_lbtr(int64_t *a) {
    unsigned char mask = (unsigned char)(1u << ((uint64_t)a[1] & 7));
    unsigned char *byte = bit_byte(a);
    int64_t was_set = !!(__atomic_fetch_and(byte, (unsigned char)~mask, __ATOMIC_SEQ_CST) & mask);
    if (stock_startos_probe_trace && guest_task_bound && guest_current == 1 &&
        (uintptr_t)a[0] == (uintptr_t)(guest_sys_semas + 18 * GUEST_SEMA_STRIDE) &&
        a[1] == 0 && stock_startos_pump_sema_trace_count < 64) {
        char breadcrumb[256];
        double ideal = 0.0, last = 0.0;
        uintptr_t active_wm = (uintptr_t)host_active_winmgr_globals(NULL);
        CHashTable *table = Fs ? Fs->hash_table : NULL;
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: task1 LBtr pump-sema was=%lld now=%u active-winmgr=%p\n",
                 (long long)was_set, !!(*byte & mask), (void *)active_wm);
        zc_output(breadcrumb);
        if (table && stock_startos_pump_sema_trace_count < 64) {
            CHashFun *screen = (CHashFun *)HashFind(
                "GrUpdateScreen", table, HTT_FUN, 1);
            CHashFun *text_bg = (CHashFun *)HashFind(
                "GrUpdateTextBG", table, HTT_FUN, 1);
            snprintf(breadcrumb, sizeof(breadcrumb),
                     "stock-startos: screen-dispatch screen=%p type=%llx flags=%x argc=%lld text-bg=%p bg-type=%llx\n",
                     screen ? screen->fun_ptr : NULL,
                     (unsigned long long)(screen ? screen->base.base.type : 0),
                     screen ? screen->base.flags : 0,
                     (long long)(screen ? screen->argc : -1),
                     text_bg ? text_bg->fun_ptr : NULL,
                     (unsigned long long)(text_bg ? text_bg->base.base.type : 0));
            zc_output(breadcrumb);
            stock_startos_pump_sema_trace_count++;
        }
        for (int64_t instance = 1; table && instance <= 8 &&
             stock_startos_pump_sema_trace_count < 64; instance++) {
            CHashGlblVar *wm = (CHashGlblVar *)HashFind(
                "winmgr", table, HTT_GLBL_VAR, instance);
            if (!wm) break;
            if (!wm->data_addr || !wm->var_class ||
                !wm->var_class->base.str ||
                strcmp(wm->var_class->base.str, "CWinMgrGlobals"))
                continue;
            ideal = last = 0.0;
            (void)guest_load_i64_member(wm->data_addr, wm->var_class,
                guest_class_member(wm->var_class, "ideal_refresh_tS"),
                (int64_t *)&ideal);
            (void)guest_load_i64_member(wm->data_addr, wm->var_class,
                guest_class_member(wm->var_class, "last_refresh_tS"),
                (int64_t *)&last);
            snprintf(breadcrumb, sizeof(breadcrumb),
                     "stock-startos: winmgr instance=%lld active=%u ideal_us=%lld last_us=%lld\n",
                     (long long)instance, wm->data_addr == (void *)active_wm,
                     (long long)(ideal * 1000000.0),
                     (long long)(last * 1000000.0));
            zc_output(breadcrumb);
            stock_startos_pump_sema_trace_count++;
        }
        stock_startos_pump_sema_trace_count++;
    }
    return was_set;
}
static int64_t host_lbtc(int64_t *a) {
    unsigned char mask = (unsigned char)(1u << ((uint64_t)a[1] & 7));
    return !!(__atomic_fetch_xor(bit_byte(a), mask, __ATOMIC_SEQ_CST) & mask);
}
static int64_t host_bts(int64_t *a) {
    /* Non-locked Bts; same bit math as LBts on this single-CPU bridge. */
    return host_lbts(a);
}
static int64_t host_btr(int64_t *a) {
    return host_lbtr(a);
}
static int64_t host_btc(int64_t *a) {
    return host_lbtc(a);
}
static int64_t host_bsf(int64_t *a) {
    uint64_t v = (uint64_t)a[0];
    return v ? (int64_t)__builtin_ctzll(v) : -1;
}
static int64_t host_bfield_ext_u32(int64_t *a) {
    const uint8_t *bytes = (const uint8_t *)(uintptr_t)a[0];
    uint64_t bit = (uint64_t)a[1];
    int64_t size = a[2];
    uint32_t value = 0;
    if (!bytes || a[1] < 0 || size < 0 || size > 32 || bit > UINT64_MAX - (uint64_t)size)
        zc_fail("BFieldExtU32 requires a valid bit offset and size 0..32");
    for (int64_t i = 0; i < size; i++) {
        uint64_t source_bit = bit + (uint64_t)i;
        value |= (uint32_t)((bytes[source_bit >> 3] >> (source_bit & 7)) & 1u) << i;
    }
    return (int64_t)value;
}
static int64_t host_bfield_or_u32(int64_t *a) {
    uint8_t *bytes = (uint8_t *)(uintptr_t)a[0];
    uint64_t bit = (uint64_t)a[1];
    uint32_t pattern = (uint32_t)a[2];
    if (!bytes || a[1] < 0 || bit > UINT64_MAX - 31)
        zc_fail("BFieldOrU32 requires a valid bit offset");
    for (uint32_t i = 0; i < 32; i++) {
        if ((pattern >> i) & 1u) {
            uint64_t target_bit = bit + i;
            bytes[target_bit >> 3] |= (uint8_t)(1u << (target_bit & 7));
        }
    }
    return 0;
}
static int64_t host_bsr(int64_t *a) {
    uint64_t v = (uint64_t)a[0];
    return v ? (int64_t)(63 - __builtin_clzll(v)) : -1;
}
static int64_t host_sqr_i64(int64_t *a) {
    uint64_t i = (uint64_t)a[0];
    return (int64_t)(i * i);
}
static int64_t host_dist_sqr_i64(int64_t *a) {
    /* Graphics coordinates are framebuffer-bounded in this port. Keep the
     * calculation in unsigned space to avoid C signed-overflow UB. */
    int64_t dx, dy;
    if (__builtin_sub_overflow(a[0], a[2], &dx) ||
        __builtin_sub_overflow(a[1], a[3], &dy))
        return INT64_MAX;
    uint64_t ax = dx < 0 ? (uint64_t)(-(dx + 1)) + 1 : (uint64_t)dx;
    uint64_t ay = dy < 0 ? (uint64_t)(-(dy + 1)) + 1 : (uint64_t)dy;
    if (ax && ax > UINT32_MAX) return INT64_MAX;
    if (ay && ay > UINT32_MAX) return INT64_MAX;
    uint64_t xx = ax * ax, yy = ay * ay;
    if (xx > INT64_MAX - yy) return INT64_MAX;
    return (int64_t)(xx + yy);
}
static int64_t host_clamp_i64(int64_t *a) {
    return a[0] < a[1] ? a[1] : a[0] > a[2] ? a[2] : a[0];
}
/* ZealOS's x86 LFBFlush raises a semaphore for the VBE image copy worker.
 * ARM64 scanout writes directly to the mapped Limine framebuffer, so there
 * is no VBE image cache to flush at this point in boot. */
static int64_t host_lfb_flush(int64_t *a) {
    (void)a;
    return 0;
}
static int64_t host_max_i64(int64_t *a) {
    return a[0] > a[1] ? a[0] : a[1];
}
static int64_t host_min_i64(int64_t *a) {
    return a[0] < a[1] ? a[0] : a[1];
}
static int64_t host_max_u64(int64_t *a) {
    uint64_t left = (uint64_t)a[0], right = (uint64_t)a[1];
    return (int64_t)(left > right ? left : right);
}
static int64_t host_min_u64(int64_t *a) {
    uint64_t left = (uint64_t)a[0], right = (uint64_t)a[1];
    return (int64_t)(left < right ? left : right);
}
static int64_t host_swap_u16(int64_t *a) {
    uint16_t *x = (uint16_t *)(uintptr_t)a[0];
    uint16_t *y = (uint16_t *)(uintptr_t)a[1];
    if (x && y) {
        uint16_t value = *x;
        *x = *y;
        *y = value;
    }
    return 0;
}
static int64_t host_swap_u32(int64_t *a) {
    uint32_t *x = (uint32_t *)(uintptr_t)a[0];
    uint32_t *y = (uint32_t *)(uintptr_t)a[1];
    if (x && y) {
        uint32_t value = *x;
        *x = *y;
        *y = value;
    }
    return 0;
}
static int64_t host_swap_u8(int64_t *a) {
    uint8_t *x = (uint8_t *)(uintptr_t)a[0];
    uint8_t *y = (uint8_t *)(uintptr_t)a[1];
    if (x && y) {
        uint8_t value = *x;
        *x = *y;
        *y = value;
    }
    return 0;
}
static int64_t host_endian_u64(int64_t *a) {
    uint64_t v = (uint64_t)a[0];
    v = ((v & 0x00000000FFFFFFFFull) << 32) | ((v & 0xFFFFFFFF00000000ull) >> 32);
    v = ((v & 0x0000FFFF0000FFFFull) << 16) | ((v & 0xFFFF0000FFFF0000ull) >> 16);
    v = ((v & 0x00FF00FF00FF00FFull) << 8) | ((v & 0xFF00FF00FF00FF00ull) >> 8);
    return (int64_t)v;
}
static int64_t host_endian_u32(int64_t *a) {
    uint32_t v = (uint32_t)a[0];
    v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
        ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
    return (int64_t)v;
}
static int64_t host_endian_u16(int64_t *a) {
    uint16_t v = (uint16_t)a[0];
    v = (uint16_t)((v << 8) | (v >> 8));
    return (int64_t)v;
}
static int64_t host_lbequal(int64_t *a) {
    unsigned char mask = (unsigned char)(1u << ((uint64_t)a[1] & 7));
    if (a[2])
        return !!(__atomic_fetch_or(bit_byte(a), mask, __ATOMIC_SEQ_CST) & mask);
    return !!(__atomic_fetch_and(bit_byte(a), (unsigned char)~mask,
                                 __ATOMIC_SEQ_CST) & mask);
}
static int64_t host_bequal(int64_t *a) {
    /* Non-locked BEqual; same bit math as LBEqual on this single-CPU bridge. */
    return host_lbequal(a);
}
/* The x86 RFLAGS interrupt-enable bit is the only flag the cooperative
 * ARM64 task bridge can preserve. Do not expose ARM DAIF bits as x86 flags. */
static int64_t host_rflags_get(int64_t *a) {
    uint64_t daif;
    (void)a;
    __asm__ volatile("mrs %0, daif" : "=r"(daif) :: "memory");
    return 2 | ((daif & (1u << 7)) ? 0 : (1u << 9));
}
static int64_t host_rflags_set(int64_t *a) {
    if (stock_startos_probe_trace && stock_startos_post_resume_trace &&
        stock_startos_post_resume_flags_count++ < 24) {
        char breadcrumb[128];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: post-resume RFlagsSet flags=%08llx\n",
                 (unsigned long long)a[0]);
        zc_output(breadcrumb);
    }
    if (a[0] & (1u << 9))
        __asm__ volatile("msr daifclr, #2" ::: "memory");
    else
        __asm__ volatile("msr daifset, #2" ::: "memory");
    __asm__ volatile("isb" ::: "memory");
    return 0;
}
static int64_t host_rflags_push(int64_t *a) {
    (void)a;
    if (!guest_task_bound)
        zc_fail("RFlagsPush requires a guest task");
    struct guest_fiber *f = &guest_fibers[guest_current];
    if (f->irq_flags_depth == 8)
        zc_fail("RFlagsPush stack full");
    f->irq_flags_stack[f->irq_flags_depth++] = (uint64_t)host_rflags_get(NULL);
    return 0;
}
static int64_t host_rflags_pop(int64_t *a) {
    (void)a;
    if (!guest_task_bound || !guest_fibers[guest_current].irq_flags_depth)
        zc_fail("RFlagsPop without RFlagsPush");
    struct guest_fiber *f = &guest_fibers[guest_current];
    int64_t flags = (int64_t)f->irq_flags_stack[--f->irq_flags_depth];
    return host_rflags_set(&flags);
}
static int64_t host_tsc(int64_t *a) {
    uint64_t ticks;
    (void)a;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
    return (int64_t)ticks;
}
static int64_t host_pass_trace(int64_t *a) {
    if (!guest_active_compile_cc)
        zc_fail("PassTrace requires an active native compilation");
    CCmpCtrl *cc = guest_active_compile_cc;
    int64_t old = cc->pass_trace;
    if (a[0])
        cc->saved_pass_trace = a[0];
    cc->pass_trace = a[0];
    return old;
}
/* ZealOS exposes compiler options through Option/OptionGet on Fs->last_cc.
 * During early stock StartOS execution the guest task mirror is not bound yet,
 * so route those calls to the active native lexer option word instead. Once a
 * source context exists, port_options already points at that task's mirrored
 * compiler state and the same implementation preserves the usual behavior. */
static int64_t host_option(int64_t *a) {
    if (!guest_active_compile_lex || !guest_active_compile_lex->port_options ||
        a[0] < 0 || a[0] >= 64)
        return 0;
    int64_t *options = guest_active_compile_lex->port_options;
    uint64_t mask = 1ull << (unsigned)a[0];
    int64_t old = (*options & (int64_t)mask) != 0;
    if (a[1]) *options |= (int64_t)mask;
    else *options &= ~(int64_t)mask;
    return old;
}
static int64_t host_option_get(int64_t *a) {
    if (!guest_active_compile_lex || !guest_active_compile_lex->port_options ||
        a[0] < 0 || a[0] >= 64)
        return 0;
    return (uint64_t)*guest_active_compile_lex->port_options >>
           (unsigned)a[0] & 1u;
}
extern volatile uint64_t g_arm64_svc_bench_hits;
static int64_t host_arm64_svc_bench(int64_t *a) {
    (void)a;
    __asm__ volatile("svc #0x42" ::: "memory");
    return 0;
}
static int64_t host_arm64_svc_bench_count(int64_t *a) {
    (void)a;
    return (int64_t)g_arm64_svc_bench_hits;
}
static uint64_t counter_now(void) {
    uint64_t ticks;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
    return ticks;
}
static uint64_t deadline_after_milliseconds(uint64_t milliseconds) {
    uint64_t frequency, seconds, ticks, remainder, fractional, per_ms;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency)
        zc_fail("generic timer frequency unavailable");
    seconds = milliseconds / 1000;
    remainder = milliseconds % 1000;
    if (seconds > (uint64_t)INT64_MAX / frequency)
        zc_fail("timed wait duration too long");
    ticks = seconds * frequency;
    per_ms = frequency / 1000;
    if (remainder && per_ms > (UINT64_MAX - ticks) / remainder)
        zc_fail("timed wait duration too long");
    fractional = per_ms * remainder +
        (frequency % 1000) * remainder / 1000;
    if (fractional > (uint64_t)INT64_MAX - ticks)
        zc_fail("timed wait duration too long");
    ticks += fractional;
    if (!ticks)
        ticks = 1;
    return counter_now() + ticks;
}
static int64_t host_monotonic_ns(int64_t *a) {
    (void)a;
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency)
        zc_fail("generic timer frequency unavailable");
    uint64_t ticks = counter_now();
    uint64_t seconds = ticks / frequency;
    uint64_t remainder = ticks % frequency;
    if (seconds > (uint64_t)INT64_MAX / 1000000000ULL)
        zc_fail("monotonic clock overflow");
    uint64_t ns = seconds * 1000000000ULL +
        remainder * 1000000000ULL / frequency;
    if (ns > (uint64_t)INT64_MAX)
        zc_fail("monotonic clock overflow");
    return (int64_t)ns;
}
static int64_t host_timer_seconds_bits(int64_t *a) {
    double seconds = (double)host_monotonic_ns(a) * 0.000000001;
    uint64_t bits;
    memcpy(&bits, &seconds, sizeof(bits));
    guest_tS_bits = bits;
    return (int64_t)bits;
}
static int64_t host_boot_clock_available(int64_t *a) {
    (void)a;
    return guest_boot_timestamp >= 0;
}
static int64_t host_unix_time_ns(int64_t *a) {
    (void)a;
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    uint64_t now = counter_now();
    if (guest_boot_timestamp < 0 || !frequency || now < guest_boot_counter)
        guest_raise(0x6b636f6c43); /* 'Clock': catchable, never fabricate a date. */
    uint64_t elapsed = now - guest_boot_counter;
    uint64_t seconds = elapsed / frequency;
    uint64_t remainder = elapsed % frequency;
    if ((uint64_t)guest_boot_timestamp > (uint64_t)INT64_MAX / 1000000000ULL ||
        seconds > (uint64_t)INT64_MAX / 1000000000ULL - (uint64_t)guest_boot_timestamp ||
        remainder > UINT64_MAX / 1000000000ULL)
        guest_raise(0x6b636f6c43);
    uint64_t ns = ((uint64_t)guest_boot_timestamp + seconds) * 1000000000ULL;
    uint64_t fraction = remainder * 1000000000ULL / frequency;
    if (fraction > (uint64_t)INT64_MAX - ns)
        guest_raise(0x6b636f6c43);
    return (int64_t)(ns + fraction);
}
static int64_t host_time_cal(int64_t *a) {
    (void)a;
    /* Source TimeCal updates both the millisecond jiffy count and F64 tS. */
    (void)host_timer_seconds_bits(NULL);
    guest_counts.jiffies = host_monotonic_ns(NULL) / 1000000;
    return guest_counts.jiffies;
}
/* Pinned CFifoU8/CFifoI64 are small power-of-two rings. This guest bridge is
 * still single-CPU, so preserving the local interrupt mask gives the same
 * producer/consumer exclusion as stock's PUSHFD/CLI critical section. It is
 * not an SMP lock; per-core FIFO ownership is a prerequisite for SMP. */
struct guest_fifo_u8 {
    uint8_t *buf;
    int64_t mask, in_ptr, out_ptr;
};
struct guest_fifo_i64 {
    int64_t *buf;
    int64_t mask, in_ptr, out_ptr;
};
_Static_assert(sizeof(struct guest_fifo_u8) == 32 &&
               sizeof(struct guest_fifo_i64) == 32,
               "pinned CFifo guest layouts");

static uint64_t guest_fifo_critical_enter(void) {
    uint64_t flags = (uint64_t)host_rflags_get(NULL);
    int64_t disabled = (int64_t)(flags & ~(UINT64_C(1) << 9));
    host_rflags_set(&disabled);
    return flags;
}
static void guest_fifo_critical_leave(uint64_t flags) {
    int64_t restore = (int64_t)flags;
    host_rflags_set(&restore);
}
static int64_t host_fifo_u8_new(int64_t *a) {
    int64_t size = a[0];
    void *mem_task = (void *)(uintptr_t)a[1];
    if (size < 1 || (uint64_t)size > DATA_BYTES ||
        ((uint64_t)size & ((uint64_t)size - 1)))
        zc_fail("FifoU8New size must be a positive power of two");
    CHeapCtrl *owner = mem_task ?
        guest_allocation_owner((int64_t)(uintptr_t)mem_task) :
        guest_allocation_owner(0);
    struct guest_fifo_u8 *fifo = arena_alloc(sizeof(*fifo), owner,
        (uintptr_t)__builtin_return_address(0));
    fifo->buf = arena_alloc(size, owner, (uintptr_t)__builtin_return_address(0));
    fifo->mask = size - 1;
    fifo->in_ptr = fifo->out_ptr = 0;
    return (int64_t)(uintptr_t)fifo;
}
static int64_t host_fifo_u8_del(int64_t *a) {
    struct guest_fifo_u8 *fifo = (void *)(uintptr_t)a[0];
    if (fifo) {
        __AIWNIOS_Free(fifo->buf);
        __AIWNIOS_Free(fifo);
    }
    return 0;
}
static int64_t host_fifo_u8_insert(int64_t *a) {
    struct guest_fifo_u8 *fifo = (void *)(uintptr_t)a[0];
    if (!fifo) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    int64_t next = (fifo->in_ptr + 1) & fifo->mask;
    if (next == fifo->out_ptr) {
        guest_fifo_critical_leave(flags);
        return 0;
    }
    fifo->buf[fifo->in_ptr] = (uint8_t)a[1];
    fifo->in_ptr = next;
    guest_fifo_critical_leave(flags);
    return 1;
}
static int64_t host_fifo_u8_remove(int64_t *a) {
    struct guest_fifo_u8 *fifo = (void *)(uintptr_t)a[0];
    uint8_t *out = (void *)(uintptr_t)a[1];
    if (!fifo || !out) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    if (fifo->in_ptr == fifo->out_ptr) {
        guest_fifo_critical_leave(flags);
        return 0;
    }
    *out = fifo->buf[fifo->out_ptr];
    fifo->out_ptr = (fifo->out_ptr + 1) & fifo->mask;
    guest_fifo_critical_leave(flags);
    return 1;
}
static int64_t host_fifo_u8_peek(int64_t *a) {
    struct guest_fifo_u8 *fifo = (void *)(uintptr_t)a[0];
    uint8_t *out = (void *)(uintptr_t)a[1];
    if (!fifo || !out) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    if (fifo->in_ptr == fifo->out_ptr) {
        guest_fifo_critical_leave(flags);
        return 0;
    }
    *out = fifo->buf[fifo->out_ptr];
    guest_fifo_critical_leave(flags);
    return 1;
}
static int64_t host_fifo_u8_flush(int64_t *a) {
    struct guest_fifo_u8 *fifo = (void *)(uintptr_t)a[0];
    if (fifo) {
        uint64_t flags = guest_fifo_critical_enter();
        fifo->out_ptr = fifo->in_ptr;
        guest_fifo_critical_leave(flags);
    }
    return 0;
}
static int64_t host_fifo_u8_count(int64_t *a) {
    struct guest_fifo_u8 *fifo = (void *)(uintptr_t)a[0];
    if (!fifo) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    int64_t count = fifo->out_ptr > fifo->in_ptr
        ? fifo->mask + 1 - (fifo->out_ptr - fifo->in_ptr)
        : fifo->in_ptr - fifo->out_ptr;
    guest_fifo_critical_leave(flags);
    return count;
}
static int64_t host_fifo_i64_new(int64_t *a) {
    int64_t size = a[0];
    void *mem_task = (void *)(uintptr_t)a[1];
    if (size < 1 || (uint64_t)size > DATA_BYTES / sizeof(int64_t) ||
        ((uint64_t)size & ((uint64_t)size - 1)))
        zc_fail("FifoI64New size must be a positive power of two");
    CHeapCtrl *owner = mem_task ?
        guest_allocation_owner((int64_t)(uintptr_t)mem_task) :
        guest_allocation_owner(0);
    struct guest_fifo_i64 *fifo = arena_alloc(sizeof(*fifo), owner,
        (uintptr_t)__builtin_return_address(0));
    fifo->buf = arena_alloc(size * (int64_t)sizeof(int64_t), owner,
        (uintptr_t)__builtin_return_address(0));
    fifo->mask = size - 1;
    fifo->in_ptr = fifo->out_ptr = 0;
    return (int64_t)(uintptr_t)fifo;
}
static int64_t host_fifo_i64_del(int64_t *a) {
    struct guest_fifo_i64 *fifo = (void *)(uintptr_t)a[0];
    if (fifo) {
        __AIWNIOS_Free(fifo->buf);
        __AIWNIOS_Free(fifo);
    }
    return 0;
}
static int64_t host_fifo_i64_insert(int64_t *a) {
    struct guest_fifo_i64 *fifo = (void *)(uintptr_t)a[0];
    if (!fifo) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    int64_t next = (fifo->in_ptr + 1) & fifo->mask;
    if (next == fifo->out_ptr) {
        guest_fifo_critical_leave(flags);
        return 0;
    }
    fifo->buf[fifo->in_ptr] = a[1];
    fifo->in_ptr = next;
    guest_fifo_critical_leave(flags);
    return 1;
}
static int64_t host_fifo_i64_remove(int64_t *a) {
    struct guest_fifo_i64 *fifo = (void *)(uintptr_t)a[0];
    int64_t *out = (void *)(uintptr_t)a[1];
    if (!fifo || !out) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    if (fifo->in_ptr == fifo->out_ptr) {
        guest_fifo_critical_leave(flags);
        return 0;
    }
    *out = fifo->buf[fifo->out_ptr];
    fifo->out_ptr = (fifo->out_ptr + 1) & fifo->mask;
    guest_fifo_critical_leave(flags);
    return 1;
}
static int64_t host_fifo_i64_peek(int64_t *a) {
    struct guest_fifo_i64 *fifo = (void *)(uintptr_t)a[0];
    int64_t *out = (void *)(uintptr_t)a[1];
    if (!fifo || !out) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    if (fifo->in_ptr == fifo->out_ptr) {
        guest_fifo_critical_leave(flags);
        return 0;
    }
    *out = fifo->buf[fifo->out_ptr];
    guest_fifo_critical_leave(flags);
    return 1;
}
static int64_t host_fifo_i64_flush_full(int64_t *a) {
    struct guest_fifo_i64 *fifo = (void *)(uintptr_t)a[0];
    if (fifo) {
        uint64_t flags = guest_fifo_critical_enter();
        fifo->out_ptr = fifo->in_ptr;
        guest_fifo_critical_leave(flags);
    }
    return 0;
}
static int64_t host_fifo_i64_count(int64_t *a) {
    struct guest_fifo_i64 *fifo = (void *)(uintptr_t)a[0];
    if (!fifo) return 0;
    uint64_t flags = guest_fifo_critical_enter();
    int64_t count = fifo->out_ptr > fifo->in_ptr
        ? fifo->mask + 1 - (fifo->out_ptr - fifo->in_ptr)
        : fifo->in_ptr - fifo->out_ptr;
    guest_fifo_critical_leave(flags);
    return count;
}
static int64_t host_sleep_until(int64_t *a) {
    uint64_t frequency;
    uint64_t milliseconds, seconds, ticks, deadline;
    int64_t now_jiffies = host_monotonic_ns(NULL) / 1000000;
    guest_counts.jiffies = now_jiffies;
    if (stock_startos_probe_trace && guest_task_bound &&
        stock_startos_sleep_trace_count < 48) {
        char breadcrumb[160];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: task%u SleepUntil target=%lld now=%lld delta=%lld\n",
                 guest_current, (long long)a[0], (long long)now_jiffies,
                 (long long)(a[0] - now_jiffies));
        zc_output(breadcrumb);
        stock_startos_sleep_trace_count++;
    }
    if (a[0] <= now_jiffies) {
        /* Real ZealOS can preempt a late window-manager refresh. This
         * cooperative scheduler must still offer a task slice when a frame
         * has already missed its deadline, or WinMgr can render forever
         * without letting the shell or input-owning terminal run. */
        if (guest_task_bound && guest_current && !guest_task_frame_active) {
            struct guest_fiber *self = &guest_fibers[guest_current];
            uint32_t was_idle = *guest_flags(self) & GUEST_IDLE;
            *guest_flags(self) |= GUEST_IDLE;
            (void)host_task_yield(NULL);
            *guest_flags(self) = (*guest_flags(self) & ~GUEST_IDLE) | was_idle;
        }
        return 0;
    }
    milliseconds = (uint64_t)(a[0] - now_jiffies);
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency)
        zc_fail("generic timer frequency unavailable");
    seconds = milliseconds / 1000;
    if (seconds > (uint64_t)INT64_MAX / frequency)
        zc_fail("SleepUntil deadline too far away");
    ticks = seconds * frequency + (milliseconds % 1000) * frequency / 1000;
    if (ticks > (uint64_t)INT64_MAX)
        zc_fail("SleepUntil deadline too far away");
    deadline = counter_now() + ticks;
    if (guest_task_exe_active) {
        /* Source compilation cannot yield while the shared compiler is active. */
        while ((int64_t)(counter_now() - deadline) < 0)
            __asm__ volatile("yield");
    } else {
        struct guest_fiber *self = &guest_fibers[guest_current];
        uint32_t was_idle = *guest_flags(self) & GUEST_IDLE;
        *guest_flags(self) |= GUEST_IDLE;
        self->wait_deadline = deadline;
        self->wait_kind = GUEST_WAIT_TIMER;
        while (!wait_ready(self)) {
            (void)host_task_yield(NULL);
            guest_counts.jiffies = host_monotonic_ns(NULL) / 1000000;
            __asm__ volatile("yield");
        }
        self->wait_kind = GUEST_WAIT_NONE;
        *guest_flags(self) = (*guest_flags(self) & ~GUEST_IDLE) | was_idle;
    }
    guest_counts.jiffies = host_monotonic_ns(NULL) / 1000000;
    return 0;
}
static int64_t host_sleep(int64_t *a) {
    if (a[0] <= 0)
        return guest_task_exe_active
            ? 0 : host_task_yield(NULL);
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency)
        zc_fail("generic timer frequency unavailable");
    uint64_t milliseconds = (uint64_t)a[0];
    uint64_t seconds = milliseconds / 1000;
    if (seconds > (uint64_t)INT64_MAX / frequency)
        zc_fail("Sleep duration too long");
    uint64_t ticks = seconds * frequency +
        (milliseconds % 1000) * frequency / 1000;
    if (ticks > (uint64_t)INT64_MAX)
        zc_fail("Sleep duration too long");
    if (!ticks)
        ticks = 1;
    uint64_t deadline = counter_now() + ticks;
    if (guest_task_exe_active) {
        /* The shared compiler cannot yield while dispatching a job. Keep
         * Sleep usable there, but run this interval without task switches. */
        while ((int64_t)(counter_now() - deadline) < 0)
            __asm__ volatile("yield");
        return 0;
    }
    struct guest_fiber *self = &guest_fibers[guest_current];
    uint32_t was_idle = *guest_flags(self) & GUEST_IDLE;
    *guest_flags(self) |= GUEST_IDLE;
    self->wait_deadline = deadline;
    self->wait_kind = GUEST_WAIT_TIMER;
    while (!wait_ready(self)) {
        (void)host_task_yield(NULL);
        __asm__ volatile("yield");
    }
    self->wait_kind = GUEST_WAIT_NONE;
    *guest_flags(self) = (*guest_flags(self) & ~GUEST_IDLE) | was_idle;
    return 0;
}
static uint8_t zeal_answer_type(int64_t raw_type) {
    switch (raw_type) {
    case RT_I8i: return 4;
    case RT_U8i: return 5;
    case RT_I16i: return 6;
    case RT_U16i: return 7;
    case RT_I32i: return 8;
    case RT_U32i: return 9;
    case RT_I64i: case RT_PTR: return 10;
    case RT_U64i: return 11;
    case RT_F64: return 14;
    default: return 3; /* ZealOS RT_U0 for statements without a value. */
    }
}
static int64_t host_to_f64(int64_t *a) {
    double value = (double)a[0];
    int64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}
static int64_t host_to_i64(int64_t *a) {
    double value;
    memcpy(&value, &a[0], sizeof(value));
    if (!(value >= -0x1p63 && value < 0x1p63))
        zc_fail("ToI64 argument is not a finite I64 value");
    return (int64_t)value;
}
static int64_t host_abs_i64(int64_t *a) {
    /* KernelB declares AbsI64 as _intern IC_ABS_I64; Aiwnios has no that opcode. */
    return a[0] < 0 ? -a[0] : a[0];
}
static int64_t host_pop_count(int64_t *a) {
    return __builtin_popcountll((uint64_t)a[0]);
}
static float host_f32_from_bits(uint32_t bits) {
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}
static uint32_t host_f32_to_bits(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}
static int host_f32_is_nan(float value) {
    uint32_t bits = host_f32_to_bits(value);
    return (bits & UINT32_C(0x7f800000)) == UINT32_C(0x7f800000) &&
           (bits & UINT32_C(0x007fffff)) != 0;
}
static int64_t host_f64_to_f32(int64_t *a) {
    double source;
    memcpy(&source, &a[0], sizeof(source));
    return (int64_t)host_f32_to_bits((float)source);
}
static int64_t host_f32_to_f64(int64_t *a) {
    float source = host_f32_from_bits((uint32_t)a[0]);
    double result = (double)source;
    int64_t bits;
    memcpy(&bits, &result, sizeof(bits));
    return bits;
}
static int64_t host_f32_rad_to_deg(int64_t *a) {
    float radians = host_f32_from_bits((uint32_t)a[0]);
    float scale = host_f32_from_bits(UINT32_C(0x3c8efa35));
    return (int64_t)host_f32_to_bits(radians * scale);
}
static int64_t host_f32_deg_to_rad(int64_t *a) {
    float degrees = host_f32_from_bits((uint32_t)a[0]);
    float scale = host_f32_from_bits(UINT32_C(0x42652ee1));
    return (int64_t)host_f32_to_bits(degrees * scale);
}
static int64_t host_cos_f32(int64_t *a) {
    float angle = host_f32_from_bits((uint32_t)a[0]);
    uint64_t cosine_bits = (uint64_t)hc_builtin_cos(
        host_f64_to_bits((double)angle));
    return (int64_t)host_f32_to_bits((float)host_f64_from_bits(cosine_bits));
}
static void host_vec4_read(uintptr_t address, float out[4]) {
    unsigned i;
    if (!address)
        zc_fail("Vector4D source pointer is null");
    for (i = 0; i < 4; ++i) {
        uint32_t bits;
        memcpy(&bits, (const void *)(address + i * sizeof(bits)), sizeof(bits));
        out[i] = host_f32_from_bits(bits);
    }
}
static void host_vec4_write(uintptr_t address, const float value[4]) {
    unsigned i;
    if (!address)
        zc_fail("Vector4D destination pointer is null");
    for (i = 0; i < 4; ++i) {
        uint32_t bits = host_f32_to_bits(value[i]);
        memcpy((void *)(address + i * sizeof(bits)), &bits, sizeof(bits));
    }
}
static int64_t host_vec4_init(int64_t *a) {
    float value[4];
    unsigned i;
    for (i = 0; i < 4; ++i)
        value[i] = (float)host_f64_from_bits((uint64_t)a[i]);
    host_vec4_write((uintptr_t)a[4], value);
    return 0;
}
static int64_t host_vec4_copy(int64_t *a) {
    float value[4];
    host_vec4_read((uintptr_t)a[0], value);
    host_vec4_write((uintptr_t)a[1], value);
    return 0;
}
static int64_t host_vec4_equal(int64_t *a) {
    float left[4], right[4];
    unsigned i;
    host_vec4_read((uintptr_t)a[0], left);
    host_vec4_read((uintptr_t)a[1], right);
    for (i = 0; i < 4; ++i)
        if (!(left[i] == right[i]))
            return 0;
    return 1;
}
enum HostVec4Op { HOST_VEC4_ADD, HOST_VEC4_SUB, HOST_VEC4_MUL,
                  HOST_VEC4_DIV, HOST_VEC4_MIN, HOST_VEC4_MAX };
static int64_t host_vec4_binary(int64_t *a, enum HostVec4Op op) {
    float left[4], right[4], result[4];
    unsigned i;
    host_vec4_read((uintptr_t)a[0], left);
    host_vec4_read((uintptr_t)a[1], right);
    for (i = 0; i < 4; ++i) {
        switch (op) {
        case HOST_VEC4_ADD: result[i] = left[i] + right[i]; break;
        case HOST_VEC4_SUB: result[i] = left[i] - right[i]; break;
        case HOST_VEC4_MUL: result[i] = left[i] * right[i]; break;
        case HOST_VEC4_DIV: result[i] = left[i] / right[i]; break;
        /* Intel MINPS/MAXPS return the second source for unordered inputs and
         * ties; spell that out instead of inheriting fmin/fmax semantics. */
        case HOST_VEC4_MIN:
            result[i] = (host_f32_is_nan(left[i]) || host_f32_is_nan(right[i]) ||
                         !(left[i] < right[i])) ? right[i] : left[i];
            break;
        case HOST_VEC4_MAX:
            result[i] = (host_f32_is_nan(left[i]) || host_f32_is_nan(right[i]) ||
                         !(left[i] > right[i])) ? right[i] : left[i];
            break;
        }
    }
    host_vec4_write((uintptr_t)a[2], result);
    return 0;
}
static int64_t host_vec4_add(int64_t *a) {
    return host_vec4_binary(a, HOST_VEC4_ADD);
}
static int64_t host_vec4_sub(int64_t *a) {
    return host_vec4_binary(a, HOST_VEC4_SUB);
}
static int64_t host_vec4_mul(int64_t *a) {
    return host_vec4_binary(a, HOST_VEC4_MUL);
}
static int64_t host_vec4_div(int64_t *a) {
    return host_vec4_binary(a, HOST_VEC4_DIV);
}
static int64_t host_vec4_min(int64_t *a) {
    return host_vec4_binary(a, HOST_VEC4_MIN);
}
static int64_t host_vec4_max(int64_t *a) {
    return host_vec4_binary(a, HOST_VEC4_MAX);
}
enum HostVec4ScalarOp { HOST_VEC4_ADD_S, HOST_VEC4_SUB_S,
                        HOST_VEC4_MUL_S, HOST_VEC4_DIV_S };
static int64_t host_vec4_scalar(int64_t *a, enum HostVec4ScalarOp op) {
    float value[4], scalar = host_f32_from_bits((uint32_t)a[1]);
    unsigned i;
    host_vec4_read((uintptr_t)a[0], value);
    for (i = 0; i < 4; ++i) {
        switch (op) {
        case HOST_VEC4_ADD_S: value[i] = value[i] + scalar; break;
        case HOST_VEC4_SUB_S: value[i] = value[i] - scalar; break;
        case HOST_VEC4_MUL_S: value[i] = value[i] * scalar; break;
        case HOST_VEC4_DIV_S: value[i] = value[i] / scalar; break;
        }
    }
    host_vec4_write((uintptr_t)a[2], value);
    return 0;
}
static int64_t host_vec4_add_s(int64_t *a) {
    return host_vec4_scalar(a, HOST_VEC4_ADD_S);
}
static int64_t host_vec4_sub_s(int64_t *a) {
    return host_vec4_scalar(a, HOST_VEC4_SUB_S);
}
static int64_t host_vec4_mul_s(int64_t *a) {
    return host_vec4_scalar(a, HOST_VEC4_MUL_S);
}
static int64_t host_vec4_div_s(int64_t *a) {
    return host_vec4_scalar(a, HOST_VEC4_DIV_S);
}
static int64_t host_vec4_negate(int64_t *a) {
    float value[4];
    unsigned i;
    host_vec4_read((uintptr_t)a[0], value);
    for (i = 0; i < 4; ++i)
        value[i] = -value[i];
    host_vec4_write((uintptr_t)a[1], value);
    return 0;
}
static int64_t host_vec4_dot(int64_t *a) {
    float left[4], right[4];
    float xz, yw;
    host_vec4_read((uintptr_t)a[0], left);
    host_vec4_read((uintptr_t)a[1], right);
    xz = left[0] * right[0] + left[2] * right[2];
    yw = left[1] * right[1] + left[3] * right[3];
    return (int64_t)host_f32_to_bits(xz + yw);
}
static int64_t host_vec3_init(int64_t *a) {
    float value[4];
    unsigned i;
    for (i = 0; i < 3; ++i)
        value[i] = (float)host_f64_from_bits((uint64_t)a[i]);
    /* The pinned Vec3 initializer writes xyz only; deterministic SIMD padding
     * avoids inheriting uninitialized stack data on ARM64. */
    value[3] = 0.0f;
    host_vec4_write((uintptr_t)a[3], value);
    return 0;
}
static int64_t host_vec3_equal(int64_t *a) {
    float left[4], right[4];
    unsigned i;
    host_vec4_read((uintptr_t)a[0], left);
    host_vec4_read((uintptr_t)a[1], right);
    for (i = 0; i < 3; ++i)
        if (!(left[i] == right[i]))
            return 0;
    return 1;
}
static int64_t host_vec3_normalize(int64_t *a) {
    float value[4], result[4];
    volatile float partial, length_squared;
    float length;
    unsigned i;
    host_vec4_read((uintptr_t)a[0], value);
    partial = value[2] * value[2] + value[0] * value[0];
    length_squared = value[1] * value[1] + partial;
    length = (float)host_f64_from_bits(hc_builtin_sqrt(
        host_f64_to_bits((double)length_squared)));
    for (i = 0; i < 4; ++i)
        result[i] = value[i] / length;
    host_vec4_write((uintptr_t)a[1], result);
    return 0;
}
static int64_t host_vec3_dot(int64_t *a) {
    float left[4], right[4];
    volatile float partial, result;
    host_vec4_read((uintptr_t)a[0], left);
    host_vec4_read((uintptr_t)a[1], right);
    partial = left[2] * right[2] + left[0] * right[0];
    result = left[1] * right[1] + partial;
    return (int64_t)host_f32_to_bits(result);
}
static int64_t host_vec3_cross(int64_t *a) {
    float left[4], right[4], result[4];
    host_vec4_read((uintptr_t)a[0], left);
    host_vec4_read((uintptr_t)a[1], right);
    result[0] = left[1] * right[2] - left[2] * right[1];
    result[1] = left[2] * right[0] - left[0] * right[2];
    result[2] = left[0] * right[1] - left[1] * right[0];
    result[3] = left[3] * right[3] - left[3] * right[3];
    host_vec4_write((uintptr_t)a[2], result);
    return 0;
}
static void host_mat4_read(uintptr_t address, float value[16]) {
    unsigned i;
    if (!address)
        zc_fail("Matrix4D source pointer is null");
    for (i = 0; i < 16; ++i) {
        uint32_t bits;
        memcpy(&bits, (const void *)(address + i * sizeof(bits)), sizeof(bits));
        value[i] = host_f32_from_bits(bits);
    }
}
static void host_mat4_write(uintptr_t address, const float value[16]) {
    unsigned i;
    if (!address)
        zc_fail("Matrix4D destination pointer is null");
    for (i = 0; i < 16; ++i) {
        uint32_t bits = host_f32_to_bits(value[i]);
        memcpy((void *)(address + i * sizeof(bits)), &bits, sizeof(bits));
    }
}
static int64_t host_mat4_mul_vector(int64_t *a) {
    float matrix[16], vector[4], result[4];
    unsigned row;
    host_mat4_read((uintptr_t)a[0], matrix);
    host_vec4_read((uintptr_t)a[1], vector);
    for (row = 0; row < 4; ++row) {
        float p0 = matrix[row] * vector[0];
        float p1 = matrix[4 + row] * vector[1];
        float p2 = matrix[8 + row] * vector[2];
        float p3 = matrix[12 + row] * vector[3];
        volatile float pair0 = p0 + p1;
        volatile float pair1 = p2 + p3;
        result[row] = pair0 + pair1;
    }
    host_vec4_write((uintptr_t)a[2], result);
    return 0;
}
static int64_t host_mat4_mul(int64_t *a) {
    float left[16], right[16], result[16];
    unsigned row, column;
    host_mat4_read((uintptr_t)a[0], left);
    host_mat4_read((uintptr_t)a[1], right);
    for (column = 0; column < 4; ++column) {
        for (row = 0; row < 4; ++row) {
            float p0 = left[row] * right[column * 4];
            float p1 = left[4 + row] * right[column * 4 + 1];
            float p2 = left[8 + row] * right[column * 4 + 2];
            float p3 = left[12 + row] * right[column * 4 + 3];
            volatile float pair0 = p0 + p1;
            volatile float pair1 = p2 + p3;
            result[column * 4 + row] = pair0 + pair1;
        }
    }
    host_mat4_write((uintptr_t)a[2], result);
    return 0;
}
static int64_t host_mat4_transpose(int64_t *a) {
    float matrix[16], result[16];
    unsigned row, column;
    host_mat4_read((uintptr_t)a[0], matrix);
    for (column = 0; column < 4; ++column)
        for (row = 0; row < 4; ++row)
            result[column * 4 + row] = matrix[row * 4 + column];
    host_mat4_write((uintptr_t)a[1], result);
    return 0;
}
static int64_t host_mat4_translation_set(int64_t *a) {
    float result[16] = {0};
    result[0] = result[5] = result[10] = result[15] = 1.0f;
    result[12] = host_f32_from_bits((uint32_t)a[0]);
    result[13] = host_f32_from_bits((uint32_t)a[1]);
    result[14] = host_f32_from_bits((uint32_t)a[2]);
    host_mat4_write((uintptr_t)a[3], result);
    return 0;
}
static int64_t host_mat4_scale_set(int64_t *a) {
    float result[16] = {0};
    result[0] = host_f32_from_bits((uint32_t)a[0]);
    result[5] = host_f32_from_bits((uint32_t)a[1]);
    result[10] = host_f32_from_bits((uint32_t)a[2]);
    result[15] = 1.0f;
    host_mat4_write((uintptr_t)a[3], result);
    return 0;
}
static int64_t host_mod_u64(int64_t *a) {
    uint64_t *quotient = (uint64_t *)(uintptr_t)a[0];
    uint64_t dividend, divisor = (uint64_t)a[1];
    if (!quotient)
        zc_fail("ModU64 quotient pointer is null");
    if (!divisor)
        zc_fail("ModU64 divisor is zero");
    dividend = *quotient;
    *quotient = dividend / divisor;
    return (int64_t)(dividend % divisor);
}
static int64_t guest_cmos_days_from_civil(int year, unsigned month,
                                          unsigned day) {
    year -= month <= 2;
    int era = (year >= 0 ? year : year - 399) / 400;
    unsigned yoe = (unsigned)(year - era * 400);
    unsigned mp = month > 2 ? month - 3 : month + 9;
    unsigned doy = (153 * mp + 2) / 5 + day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}
static void guest_cmos_civil_from_days(int64_t days, int *year,
                                       unsigned *month, unsigned *day) {
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)yoe + (int)(era * 400);
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = y + (*month <= 2);
}
static uint8_t guest_cmos_decode(uint8_t value) {
    if (guest_cmos_status_b & 0x04)
        return value;
    return (uint8_t)((value >> 4) * 10 + (value & 0x0f));
}
static uint8_t guest_cmos_encode(uint8_t value) {
    if (guest_cmos_status_b & 0x04)
        return value;
    return (uint8_t)((value / 10) << 4 | value % 10);
}
static int guest_cmos_valid_date(unsigned year, unsigned month, unsigned day) {
    static const uint8_t month_days[12] =
        {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned limit;
    if (month < 1 || month > 12)
        return 0;
    limit = month_days[month - 1];
    if (month == 2 && !(year % 4) && ((year % 100) || !(year % 400)))
        limit++;
    return day >= 1 && day <= limit;
}
static int guest_cmos_current_fields(uint8_t fields[10]) {
    int64_t ns = host_unix_time_ns(NULL);
    int64_t seconds = ns / 1000000000LL + guest_cmos_epoch_adjust;
    int64_t days = seconds / 86400;
    int64_t day_seconds = seconds % 86400;
    if (day_seconds < 0) {
        day_seconds += 86400;
        days--;
    }
    int year;
    unsigned month, day;
    guest_cmos_civil_from_days(days, &year, &month, &day);
    if (year < 2000 || year > 2255)
        zc_fail("ARM64 CMOS clock year is outside stock's 2000-2255 range");
    fields[0] = (uint8_t)(day_seconds % 60);
    fields[2] = (uint8_t)(day_seconds / 60 % 60);
    fields[4] = (uint8_t)(day_seconds / 3600);
    fields[6] = (uint8_t)((days + 4) % 7); /* Stock uses Sunday = 0. */
    fields[7] = (uint8_t)day;
    fields[8] = (uint8_t)month;
    fields[9] = (uint8_t)(year - 2000);
    return 1;
}
static int64_t host_in_u8_cmos(int64_t *a) {
    uint16_t port = (uint16_t)a[0];
    uint8_t fields[10] = {0};
    uint8_t reg;
    if (port != 0x71)
        zc_fail("ARM64 runtime supports only stock CMOS data port 0x71");
    reg = guest_cmos_index & 0x7f;
    switch (reg) {
    case 0x00: case 0x02: case 0x04: case 0x06:
    case 0x07: case 0x08: case 0x09:
        guest_cmos_current_fields(fields);
        if (guest_cmos_shadow_valid & (1u << reg))
            return guest_cmos_encode(guest_cmos_shadow[reg]);
        if (reg == 0x00) return guest_cmos_encode(fields[0]);
        if (reg == 0x02) return guest_cmos_encode(fields[2]);
        if (reg == 0x04) return guest_cmos_encode(fields[4]);
        if (reg == 0x06) return guest_cmos_encode(fields[6]);
        if (reg == 0x07) return guest_cmos_encode(fields[7]);
        if (reg == 0x08) return guest_cmos_encode(fields[8]);
        return guest_cmos_encode(fields[9]);
    case 0x0a:
        return 0; /* The synthetic RTC never reports an update in progress. */
    case 0x0b:
        return guest_cmos_status_b;
    default:
        return 0;
    }
}
static int64_t host_out_u8_cmos(int64_t *a) {
    uint16_t port = (uint16_t)a[0];
    uint8_t value = (uint8_t)a[1];
    uint8_t reg;
    if (port == 0x70) {
        guest_cmos_index = value & 0x7f;
        return 0;
    }
    if (port != 0x71)
        zc_fail("ARM64 runtime supports only stock CMOS ports 0x70/0x71");
    reg = guest_cmos_index & 0x7f;
    if (reg == 0x0b) {
        guest_cmos_status_b = value;
        return 0;
    }
    if (reg == 0x06)
        return 0; /* Day-of-week is derived from the Gregorian date. */
    if (reg != 0x00 && reg != 0x02 && reg != 0x04 &&
        reg != 0x07 && reg != 0x08 && reg != 0x09)
        return 0;
    /* Keep a pending register value while a multi-register TimeSet sequence
     * passes through temporarily invalid combinations such as 2026-02-29.
     * A valid single-field write commits immediately; a valid final sequence
     * commits the resulting wall clock and resumes ticking. */
    uint8_t fields[10] = {0};
    uint8_t decoded = guest_cmos_decode(value);
    guest_cmos_shadow[reg] = decoded;
    guest_cmos_shadow_valid |= (uint16_t)(1u << reg);
    guest_cmos_current_fields(fields);
    const uint8_t regs[] = {0x00, 0x02, 0x04, 0x07, 0x08, 0x09};
    for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        uint8_t r = regs[i];
        if (!(guest_cmos_shadow_valid & (1u << r)))
            continue;
        if (r == 0x00) fields[0] = guest_cmos_shadow[r];
        else if (r == 0x02) fields[2] = guest_cmos_shadow[r];
        else if (r == 0x04) fields[4] = guest_cmos_shadow[r];
        else if (r == 0x07) fields[7] = guest_cmos_shadow[r];
        else if (r == 0x08) fields[8] = guest_cmos_shadow[r];
        else if (r == 0x09) fields[9] = guest_cmos_shadow[r];
    }
    unsigned month = fields[8], day = fields[7], hour = fields[4];
    unsigned minute = fields[2], second = fields[0];
    unsigned year = 2000u + fields[9];
    if (guest_cmos_valid_date(year, month, day) &&
        hour <= 23 && minute <= 59 && second <= 59) {
        int64_t target = guest_cmos_days_from_civil((int)year, month, day) * 86400 +
                         hour * 3600 + minute * 60 + second;
        int64_t now = host_unix_time_ns(NULL) / 1000000000LL;
        guest_cmos_epoch_adjust = target - now;
        guest_cmos_shadow_valid = 0;
    }
    return 0;
}
static int64_t host_sign_i64(int64_t *a) {
    /* Compare rather than negate: I64_MIN must also return -1. */
    return (a[0] > 0) - (a[0] < 0);
}
static int64_t host_abs_f64(int64_t *a) {
    /* Preserve NaN payloads while applying IEEE-754 absolute value. */
    return (int64_t)((uint64_t)a[0] & UINT64_C(0x7fffffffffffffff));
}
static int64_t host_sqr_f64(int64_t *a) {
    double value = host_f64_from_bits((uint64_t)a[0]);
    return (int64_t)host_f64_to_bits(value * value);
}
static int64_t host_pow10_i64(int64_t *a) {
    int64_t exponent = a[0];
    double value;
    uint64_t bits;
    if (exponent > 308)
        value = __builtin_inf();
    else if (exponent < -308)
        value = 0.0;
    else
        value = pow10_values[exponent + 309];
    memcpy(&bits, &value, sizeof(bits));
    return (int64_t)bits;
}
static int64_t host_to_bool(int64_t *a) {
    /* KernelB declares ToBool as _intern IC_TO_BOOL; bind host until call sites
     * lower to the IC_TO_BOOL opcode. */
    return a[0] != 0;
}
static int64_t host_to_upper(int64_t *a) {
    int64_t ch = a[0] & 0xff;
    if (ch >= 'a' && ch <= 'z')
        ch = ch - 'a' + 'A';
    return ch;
}
static void guest_copy_ctrl_alt_desc(char *dst, size_t capacity,
                                     uintptr_t source) {
    uintptr_t begin, end;
    size_t available, count;
    if (!dst || !capacity)
        return;
    dst[0] = 0;
    begin = (uintptr_t)data_arena;
    end = begin + sizeof(data_arena);
    if (source >= begin && source < end)
        available = (size_t)(end - source);
    else {
        begin = (uintptr_t)code_arena;
        end = begin + sizeof(code_arena);
        if (source < begin || source >= end)
            return;
        available = (size_t)(end - source);
    }
    count = available < capacity ? available : capacity;
    for (size_t i = 0; i < count; i++) {
        dst[i] = *(const char *)(source + i);
        if (!dst[i])
            return;
    }
    dst[capacity - 1] = 0;
}
static int64_t host_ctrl_alt_cb_set(int64_t *a) {
    /* Preserve callback registrations and their user-facing descriptions for
     * the guarded Message.ZC input overlay and the Ctrl-Alt key-map help. */
    int64_t key_char = a[0] & 0xff;
    if (key_char >= 'a' && key_char <= 'z')
        key_char = key_char - 'a' + 'A';
    int64_t index = key_char - 'A';
    if (index >= 0 && index < 26) {
        guest_ctrl_alt_cbs[index] = (uint64_t)a[1];
        guest_ctrl_alt_no_shift_descs[index][0] = 0;
        guest_ctrl_alt_shift_descs[index][0] = 0;
        if (a[2])
            guest_copy_ctrl_alt_desc(guest_ctrl_alt_no_shift_descs[index],
                                     sizeof(guest_ctrl_alt_no_shift_descs[index]),
                                     (uintptr_t)a[2]);
        if (a[3])
            guest_copy_ctrl_alt_desc(guest_ctrl_alt_shift_descs[index],
                                     sizeof(guest_ctrl_alt_shift_descs[index]),
                                     (uintptr_t)a[3]);
    }
    return 0;
}
static int64_t host_ctrl_alt_map_print(int64_t *a) {
    char output[8192];
    char no_shift_desc[96], shift_desc[96];
    size_t used = 0;
    int no_shift = a[0] != 0;
    int shift = a[1] != 0;
    if (no_shift)
        used += (size_t)snprintf(output + used, sizeof(output) - used,
                                 "Ctrl-Alt-Delete: Cmd /Reboot\n");
    for (int index = 0; index < 26 && used < sizeof(output); index++) {
        if (!guest_ctrl_alt_callback(index))
            continue;
        int have_no_shift = guest_ctrl_alt_copy_desc(index, 0, no_shift_desc,
                                                      sizeof(no_shift_desc));
        int have_shift = guest_ctrl_alt_copy_desc(index, 1, shift_desc,
                                                   sizeof(shift_desc));
        if (!have_no_shift)
            snprintf(no_shift_desc, sizeof(no_shift_desc), "%s",
                     guest_ctrl_alt_no_shift_descs[index]);
        if (!have_shift)
            snprintf(shift_desc, sizeof(shift_desc), "%s",
                     guest_ctrl_alt_shift_descs[index]);
        if (no_shift && no_shift_desc[0])
            used += (size_t)snprintf(output + used, sizeof(output) - used,
                                     "Ctrl-Alt-%c: %s\n", 'A' + index,
                                     no_shift_desc);
        if (shift && shift_desc[0] &&
            used < sizeof(output))
            used += (size_t)snprintf(output + used, sizeof(output) - used,
                                     "Ctrl-Alt-Shift-%c: %s\n", 'A' + index,
                                     shift_desc);
    }
    if (used >= sizeof(output))
        output[sizeof(output) - 1] = 0;
    else
        output[used] = 0;
    if (output[0]) {
        zc_output(output);
        guest_task_text_output(output);
    }
    return (int64_t)used;
}
static int task_field(CHashClass *cls, const char *name, int64_t size, int64_t expected_off) {
    CMemberLst *m = MemberFind((char *)name, cls);
    int64_t count = m && m->dim.total_cnt > 0 ? m->dim.total_cnt : 1;
    return m && m->member_class && m->member_class->sz > 0 &&
           m->member_class->sz <= size && m->member_class->sz * count == size &&
           m->off >= 0 && m->off <= cls->sz - size &&
           (expected_off < 0 || m->off == expected_off);
}
static size_t required_field_offset(CHashClass *cls, const char *name,
                                    size_t field_size) {
    CMemberLst *member = cls ? MemberFind((char *)name, cls) : NULL;
    if (!member || member->off < 0 ||
        (uint64_t)member->off > (uint64_t)cls->sz ||
        field_size > (uint64_t)cls->sz - (uint64_t)member->off)
        zc_fail("pinned ScreenCast field layout mismatch");
    return (size_t)member->off;
}
static void bind_screencast_layout(void) {
    CHashClass *state = (CHashClass *)HashFind(
        "CScreenCastGlobals", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *sound = (CHashClass *)HashFind(
        "CSoundData", Fs->hash_table, HTT_CLASS, 1);
    CMemberLst *head;
    if (!state || !sound || state->sz <= 0 || state->sz > (1 << 20) ||
        sound->sz <= 0 || sound->sz > 1024)
        zc_fail("invalid pinned ScreenCast class layout");
    head = MemberFind("sound_head", state);
    if (!head || head->off < 0 || head->member_class != sound ||
        (uint64_t)head->off > (uint64_t)state->sz ||
        (uint64_t)sound->sz > (uint64_t)state->sz - (uint64_t)head->off)
        zc_fail("pinned ScreenCast sound-head layout mismatch");
    guest_screencast_layout.state_size = (size_t)state->sz;
    guest_screencast_layout.sound_head_off = (size_t)head->off;
    guest_screencast_layout.t0_now_off = required_field_offset(state, "t0_now", 8);
    guest_screencast_layout.t0_tS_off = required_field_offset(state, "t0_tS", 8);
    guest_screencast_layout.print_format_off = required_field_offset(state, "print_format", 8);
    guest_screencast_layout.dc_off = required_field_offset(state, "dc", 8);
    guest_screencast_layout.dc2_alias_off = required_field_offset(state, "dc2_alias", 8);
    guest_screencast_layout.record_off = required_field_offset(state, "record", 1);
    guest_screencast_layout.just_audio_off = required_field_offset(state, "just_audio", 1);
    guest_screencast_layout.ona_off = required_field_offset(state, "ona", 1);
    guest_screencast_layout.sound_size = (size_t)sound->sz;
    guest_screencast_layout.sound_next_off = required_field_offset(sound, "next", 8);
    guest_screencast_layout.sound_last_off = required_field_offset(sound, "last", 8);
    guest_screencast_layout.sound_tS_off = required_field_offset(sound, "tS", 8);
    guest_screencast_layout.sound_ona_off = required_field_offset(sound, "ona", 1);
    guest_screencast_layout.ready = 1;
}
static void bind_guest_task(void) {
    CHashClass *cls = (CHashClass *)HashFind("CTask", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *heap = (CHashClass *)HashFind("CHeapCtrl", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *ctrl = (CHashClass *)HashFind("CJobCtrl", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *job = (CHashClass *)HashFind("CJob", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *counts = (CHashClass *)HashFind("CCountsGlobals", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *cc = (CHashClass *)HashFind("CCompCtrl", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *lf = (CHashClass *)HashFind("CLexFile", Fs->hash_table, HTT_CLASS, 1);
    CHashClass *fun_cls = (CHashClass *)HashFind("CHashFun", Fs->hash_table, HTT_CLASS, 1);
    CHashFun *fun = (CHashFun *)HashFind("Fs", Fs->hash_table, HTT_FUN, 1);
    if (!cls || !heap || !ctrl || !job || !counts || !cc || !lf || !fun_cls || !fun || !fun->import_name ||
        (strcmp(fun->import_name, "IC_FS") && strcmp(fun->import_name, "0x15")) ||
        fun->argc || fun->return_class != cls + 1 ||
        cls->sz <= 0 || cls->sz > (int64_t)sizeof(guest_fibers[0].words) ||
        heap->sz <= 0 || heap->sz > (int64_t)sizeof(guest_fibers[0].heap_words) ||
        !task_field(cls, "addr", 8, 0) ||
        !task_field(cls, "task_signature", 4, 8) ||
        !task_field(cls, "win_inhibit", 4, 12) ||
        !task_field(cls, "wake_jiffy", 8, 16) ||
        !task_field(cls, "task_flags", 4, 24) ||
        !task_field(cls, "display_flags", 4, 28) ||
        !task_field(cls, "rand_seed", 8, -1) ||
        !task_field(cls, "parent_task", 8, -1) ||
        !task_field(cls, "gs", 8, -1) ||
        !task_field(cls, "next_task", 8, -1) ||
        !task_field(cls, "last_task", 8, -1) ||
        !task_field(cls, "next_sibling_task", 8, -1) ||
        !task_field(cls, "last_sibling_task", 8, -1) ||
        !task_field(cls, "next_child_task", 8, -1) ||
        !task_field(cls, "last_child_task", 8, -1) ||
        !task_field(cls, "next_ctrl", 8, -1) ||
        !task_field(cls, "last_ctrl", 8, -1) ||
        !task_field(cls, "popup_task", 8, -1) ||
        !task_field(cls, "last_input_filter_task", 8, -1) ||
        !task_field(cls, "next_input_filter_task", 8, -1) ||
        !task_field(cls, "next_ode", 8, -1) ||
        !task_field(cls, "last_ode", 8, -1) ||
        !task_field(cls, "server_ctrl", 40, -1) ||
        !task_field(cls, "task_num", 8, -1) ||
        !task_field(cls, "task_name", 32, -1) ||
        !task_field(cls, "task_title", STR_LEN, -1) ||
        !task_field(cls, "title_src", 1, -1) ||
        !task_field(cls, "win_left", 8, -1) ||
        !task_field(cls, "win_right", 8, -1) ||
        !task_field(cls, "win_top", 8, -1) ||
        !task_field(cls, "win_bottom", 8, -1) ||
        !task_field(cls, "text_attr", 1, -1) ||
        !task_field(cls, "code_heap", 8, -1) ||
        !task_field(cls, "data_heap", 8, -1) ||
        !task_field(cls, "answer", 8, -1) ||
        !task_field(cls, "answer_type", 1, -1) ||
        !task_field(cls, "answer_time", 8, -1) ||
        !task_field(cls, "new_answer", 1, -1) ||
        !task_field(cls, "task_end_cb", 8, -1) ||
        !task_field(cls, "except_ch", 8, -1) ||
        !task_field(cls, "catch_except", 1, -1) ||
        !task_field(cls, "hash_table", 8, -1) ||
        !task_field(cls, "cur_dir", 8, -1) ||
        !task_field(cls, "next_cc", 8, -1) ||
        !task_field(cls, "last_cc", 8, -1) ||
        !task_field(cls, "last_fun", 8, -1) ||
        !task_field(heap, "hc_signature", 4, 8) ||
        !task_field(heap, "used_u8s", 8, -1) ||
        !task_field(heap, "alloced_u8s", 8, -1) ||
        !task_field(heap, "mem_task", 8, -1))
        zc_fail("pinned task/heap layout or Fs signature mismatch");
    if (cc->sz < 16 || cc->sz > 4096 || lf->sz < 8 || lf->sz > 256 ||
        !task_field(cc, "next", 8, 0) || !task_field(cc, "last", 8, 8) ||
        !task_field(cc, "flags", 8, -1) || !task_field(cc, "opts", 8, -1) ||
        !task_field(cc, "lex_include_stack", 8, -1) ||
        !task_field(cc, "error_count", 8, -1) ||
        !task_field(cc, "token", 8, -1) ||
        !task_field(lf, "next", 8, 0) || !task_field(lf, "buf", 8, -1) ||
        !task_field(lf, "buf_ptr", 8, -1) || !task_field(lf, "line_num", 8, -1) ||
        !task_field(lf, "flags", 8, -1) || !task_field(lf, "full_name", 8, -1) ||
        !task_field(lf, "depth", 4, -1) || !task_field(lf, "doc", 8, -1) ||
        !task_field(lf, "cur_entry", 8, -1))
        zc_fail("pinned compiler context layout mismatch");
    guest_next_cc_off = MemberFind("next_cc", cls)->off;
    guest_last_cc_off = MemberFind("last_cc", cls)->off;
    if (fun_cls->sz < 16 || fun_cls->sz > 1024 ||
        !task_field(fun_cls, "str", 8, -1) ||
        !task_field(fun_cls, "type", 4, -1) ||
        !task_field(fun_cls, "flags", 2, -1) ||
        !task_field(fun_cls, "arg_count", 4, -1) ||
        !task_field(fun_cls, "exe_addr", 8, -1))
        zc_fail("pinned last-function layout mismatch");
    guest_last_fun_off = MemberFind("last_fun", cls)->off;
    guest_fun_size = fun_cls->sz;
    guest_fun_name_off = MemberFind("str", fun_cls)->off;
    guest_fun_type_off = MemberFind("type", fun_cls)->off;
    guest_fun_flags_off = MemberFind("flags", fun_cls)->off;
    guest_fun_argc_off = MemberFind("arg_count", fun_cls)->off;
    guest_fun_code_off = MemberFind("exe_addr", fun_cls)->off;
    if (guest_last_cc_off != guest_next_cc_off + 8)
        zc_fail("pinned compiler queue sentinel layout mismatch");
    guest_cc_size = cc->sz;
    guest_cc_flags_off = MemberFind("flags", cc)->off;
    guest_cc_opts_off = MemberFind("opts", cc)->off;
    guest_cc_files_off = MemberFind("lex_include_stack", cc)->off;
    guest_cc_errors_off = MemberFind("error_count", cc)->off;
    guest_cc_token_off = MemberFind("token", cc)->off;
    guest_lex_size = lf->sz;
    guest_lex_buf_off = MemberFind("buf", lf)->off;
    guest_lex_ptr_off = MemberFind("buf_ptr", lf)->off;
    guest_lex_line_off = MemberFind("line_num", lf)->off;
    guest_lex_flags_off = MemberFind("flags", lf)->off;
    guest_lex_name_off = MemberFind("full_name", lf)->off;
    guest_lex_depth_off = MemberFind("depth", lf)->off;
    if (!task_field(lf, "line_start", 8, -1))
        zc_fail("pinned lexer line-start layout mismatch");
    guest_lex_start_off = MemberFind("line_start", lf)->off;
    guest_lex_doc_off = MemberFind("doc", lf)->off;
    guest_lex_entry_off = MemberFind("cur_entry", lf)->off;
    if (ctrl->sz != 40 || !task_field(ctrl, "next_waiting", 8, 0) ||
        !task_field(ctrl, "last_waiting", 8, 8) ||
        !task_field(ctrl, "next_done", 8, 16) ||
        !task_field(ctrl, "last_done", 8, 24))
        zc_fail("pinned job control layout mismatch");
    if (job->sz != sizeof(struct guest_job) ||
        !task_field(job, "next", 8, 0) || !task_field(job, "last", 8, 8) ||
        !task_field(job, "ctrl", 8, 16) || !task_field(job, "job_code", 8, 24) ||
        !task_field(job, "flags", 8, 32) || !task_field(job, "message_code", 8, 40) ||
        !task_field(job, "aux_str", 8, 64) ||
        !task_field(job, "aux1", 8, 72) || !task_field(job, "aux2", 8, 80) ||
        !task_field(job, "res", 8, 88) ||
        !task_field(job, "spawned_task", 8, 96) ||
        !task_field(job, "master_task", 8, 104))
        zc_fail("pinned message job layout mismatch");
    if (counts->sz < 41 || counts->sz > (int64_t)sizeof(guest_counts) ||
        !task_field(counts, "time_stamp_freq", 8, 16) ||
        !task_field(counts, "time_stamp_freq_initial", 8, 32) ||
        !task_field(counts, "time_stamp_calibrated", 1, 40))
        zc_fail("pinned counts layout mismatch");
    guest_parent_off = MemberFind("parent_task", cls)->off;
    guest_wake_jiffy_off = MemberFind("wake_jiffy", cls)->off;
    guest_gs_off = MemberFind("gs", cls)->off;
    guest_next_task_off = MemberFind("next_task", cls)->off;
    guest_last_task_off = MemberFind("last_task", cls)->off;
    guest_next_sibling_off = MemberFind("next_sibling_task", cls)->off;
    guest_last_sibling_off = MemberFind("last_sibling_task", cls)->off;
    guest_next_child_off = MemberFind("next_child_task", cls)->off;
    guest_last_child_off = MemberFind("last_child_task", cls)->off;
    guest_next_ctrl_off = MemberFind("next_ctrl", cls)->off;
    guest_last_ctrl_off = MemberFind("last_ctrl", cls)->off;
    if (guest_next_child_off < guest_next_sibling_off ||
        guest_last_child_off - guest_next_child_off !=
        guest_last_sibling_off - guest_next_sibling_off ||
        guest_last_sibling_off - guest_next_sibling_off != 8)
        zc_fail("pinned task child sentinel layout mismatch");
    guest_popup_off = MemberFind("popup_task", cls)->off;
    guest_input_filter_off = MemberFind("last_input_filter_task", cls)->off;
    guest_next_filter_off = MemberFind("next_input_filter_task", cls)->off;
    guest_next_ode_off = MemberFind("next_ode", cls)->off;
    guest_last_ode_off = MemberFind("last_ode", cls)->off;
    guest_server_ctrl_off = MemberFind("server_ctrl", cls)->off;
    guest_number_off = MemberFind("task_num", cls)->off;
    guest_name_off = MemberFind("task_name", cls)->off;
    guest_title_off = MemberFind("task_title", cls)->off;
    guest_title_src_off = MemberFind("title_src", cls)->off;
    guest_flags_off = MemberFind("task_flags", cls)->off;
    guest_display_flags_off = MemberFind("display_flags", cls)->off;
    guest_put_doc_off = MemberFind("put_doc", cls)->off;
    guest_display_doc_off = MemberFind("display_doc", cls)->off;
    guest_border_doc_off = MemberFind("border_doc", cls)->off;
    guest_win_inhibit_off = MemberFind("win_inhibit", cls)->off;
    guest_win_left_off = MemberFind("win_left", cls)->off;
    guest_win_right_off = MemberFind("win_right", cls)->off;
    guest_win_top_off = MemberFind("win_top", cls)->off;
    guest_win_bottom_off = MemberFind("win_bottom", cls)->off;
    guest_text_attr_off = MemberFind("text_attr", cls)->off;
    guest_win_inhibit_off = MemberFind("win_inhibit", cls)->off;
    guest_data_heap_off = MemberFind("data_heap", cls)->off;
    guest_code_heap_off = MemberFind("code_heap", cls)->off;
    guest_answer_off = MemberFind("answer", cls)->off;
    guest_answer_type_off = MemberFind("answer_type", cls)->off;
    guest_answer_time_off = MemberFind("answer_time", cls)->off;
    guest_new_answer_off = MemberFind("new_answer", cls)->off;
    guest_end_cb_off = MemberFind("task_end_cb", cls)->off;
    guest_except_ch_off = MemberFind("except_ch", cls)->off;
    guest_catch_except_off = MemberFind("catch_except", cls)->off;
    guest_hash_table_off = MemberFind("hash_table", cls)->off;
    guest_cur_dir_off = MemberFind("cur_dir", cls)->off;
    guest_heap_sig_off = MemberFind("hc_signature", heap)->off;
    guest_heap_used_off = MemberFind("used_u8s", heap)->off;
    guest_heap_alloced_off = MemberFind("alloced_u8s", heap)->off;
    guest_heap_task_off = MemberFind("mem_task", heap)->off;
    memset(guest_fibers, 0, sizeof(guest_fibers));
    memset(guest_progresses, 0, sizeof(guest_progresses));
    guest_current = guest_completed = 0;
    guest_task_serial = 0;
    guest_job_count = 0;
    guest_task_exe_active = 0;
    guest_job_call_active = 0;
    guest_focus_task = NULL;
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency || frequency > INT64_MAX)
        zc_fail("generic timer frequency unavailable");
    guest_counts.time_stamp_freq = (int64_t)frequency;
    guest_counts.time_stamp_kHz_freq = (int64_t)(frequency / 1000);
    guest_counts.time_stamp_freq_initial = (int64_t)frequency;
    guest_counts.time_stamp_calibrated = 1;
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    guest_sys_cache_line_width = (int64_t)(4ull << ((ctr >> 16) & 15));
    guest_mem_heap_base = (uintptr_t)data_arena;
    guest_mem_heap_limit = (uintptr_t)data_arena + DATA_BYTES - 1;
    init_guest_compile_time();
    init_guest_fiber(0, NULL, "Root");
    set_guest_task(guest_fibers[0].words);
    guest_task_bound = 1;
    PrsBindCSymbol("Fs", host_fs, 0);
    PrsBindCSymbol("Gs", host_gs, 0);
    PrsBindCSymbol("mp_count", &guest_mp_count, 0);
    PrsBindCSymbol("sys_cache_line_width", &guest_sys_cache_line_width, 0);
    PrsBindCSymbol("sys_compile_time", &guest_sys_compile_time, 0);
    PrsBindCSymbol("sys_focus_task", &guest_focus_task, 0);
    PrsBindCSymbol("sys_progresses", guest_progresses, 0);
    for (unsigned i = 0; i < 4; i++) {
        char name[32];
        snprintf(name, sizeof(name), "progress%u", i+1);
        PrsBindCSymbol(name, &guest_progresses[i].val, 0);
        snprintf(name, sizeof(name), "progress%u_max", i+1);
        PrsBindCSymbol(name, &guest_progresses[i].max, 0);
        snprintf(name, sizeof(name), "progress%u_t0", i+1);
        PrsBindCSymbol(name, &guest_progresses[i].t0, 0);
        snprintf(name, sizeof(name), "progress%u_tf", i+1);
        PrsBindCSymbol(name, &guest_progresses[i].tf, 0);
        snprintf(name, sizeof(name), "progress%u_desc", i+1);
        PrsBindCSymbol(name, guest_progresses[i].desc, 0);
    }
    PrsBindCSymbol("Bt", host_bt, 2);
    PrsBindCSymbol("Bts", host_bts, 2);
    PrsBindCSymbol("Btr", host_btr, 2);
    PrsBindCSymbol("Btc", host_btc, 2);
    PrsBindCSymbol("Bsf", host_bsf, 1);
    PrsBindCSymbol("Bsr", host_bsr, 1);
    PrsBindCSymbol("BFieldExtU32", host_bfield_ext_u32, 3);
    PrsBindCSymbol("BFieldOrU32", host_bfield_or_u32, 3);
    PrsBindCSymbol("SqrI64", host_sqr_i64, 1);
    PrsBindCSymbol("EndianU16", host_endian_u16, 1);
    PrsBindCSymbol("EndianU32", host_endian_u32, 1);
    PrsBindCSymbol("EndianU64", host_endian_u64, 1);
    PrsBindCSymbol("StrLen", host_str_len, 1);
    PrsBindCSymbol("StrNICompare", host_str_nicompare, 3);
    PrsBindCSymbol("StrIMatch", host_str_imatch, 2);
    PrsBindCSymbol("LBts", host_lbts, 2);
    PrsBindCSymbol("LBtr", host_lbtr, 2);
    PrsBindCSymbol("LBtc", host_lbtc, 2);
    PrsBindCSymbol("LBEqual", host_lbequal, 3);
    PrsBindCSymbol("BEqual", host_bequal, 3);
    PrsBindCSymbol("QueueInit", host_queue_init, 1);
    PrsBindCSymbol("QueueInsert", host_queue_insert, 2);
    PrsBindCSymbol("QueueInsertRev", host_queue_insert_rev, 2);
    PrsBindCSymbol("QueueRemove", host_queue_remove, 1);
    PrsBindCSymbol("RFlagsGet", host_rflags_get, 0);
    PrsBindCSymbol("RFlagsSet", host_rflags_set, 1);
    PrsBindCSymbol("TSCGet", host_tsc, 0);
    PrsBindCSymbol("PassTrace", host_pass_trace, 1);
    PrsBindCSymbol("Arm64SvcBench", host_arm64_svc_bench, 0);
    PrsBindCSymbol("Arm64SvcBenchCount", host_arm64_svc_bench_count, 0);
    PrsBindCSymbol("ZcMonotonicNs", host_monotonic_ns, 0);
    PrsBindCSymbol("ToF64", host_to_f64, 1);
    PrsBindCSymbol("ToI64", host_to_i64, 1);
    PrsBindCSymbol("AbsI64", host_abs_i64, 1);
    PrsBindCSymbol("F64ToF32", host_f64_to_f32, 1);
    PrsBindCSymbol("F32ToF64", host_f32_to_f64, 1);
    PrsBindCSymbol("F32RadToDeg", host_f32_rad_to_deg, 1);
    PrsBindCSymbol("F32DegToRad", host_f32_deg_to_rad, 1);
    PrsBindCSymbol("CosF32", host_cos_f32, 1);
    PrsBindCSymbol("Vector4DInit", host_vec4_init, 5);
    PrsBindCSymbol("Vector4DCopy", host_vec4_copy, 2);
    PrsBindCSymbol("Vector4DIsEqual", host_vec4_equal, 2);
    PrsBindCSymbol("Vector4DAdd", host_vec4_add, 3);
    PrsBindCSymbol("Vector4DAddS", host_vec4_add_s, 3);
    PrsBindCSymbol("Vector4DSub", host_vec4_sub, 3);
    PrsBindCSymbol("Vector4DSubS", host_vec4_sub_s, 3);
    PrsBindCSymbol("Vector4DMul", host_vec4_mul, 3);
    PrsBindCSymbol("Vector4DMulS", host_vec4_mul_s, 3);
    PrsBindCSymbol("Vector4DDiv", host_vec4_div, 3);
    PrsBindCSymbol("Vector4DDivS", host_vec4_div_s, 3);
    PrsBindCSymbol("Vector4DMin", host_vec4_min, 3);
    PrsBindCSymbol("Vector4DMax", host_vec4_max, 3);
    PrsBindCSymbol("Vector4DNegate", host_vec4_negate, 2);
    PrsBindCSymbol("Vector4DDot", host_vec4_dot, 2);
    PrsBindCSymbol("Vector3DInit", host_vec3_init, 4);
    PrsBindCSymbol("Vector3DCopy", host_vec4_copy, 2);
    PrsBindCSymbol("Vector3DIsEqual", host_vec3_equal, 2);
    PrsBindCSymbol("Vector3DAdd", host_vec4_add, 3);
    PrsBindCSymbol("Vector3DAddS", host_vec4_add_s, 3);
    PrsBindCSymbol("Vector3DSub", host_vec4_sub, 3);
    PrsBindCSymbol("Vector3DSubS", host_vec4_sub_s, 3);
    PrsBindCSymbol("Vector3DMul", host_vec4_mul, 3);
    PrsBindCSymbol("Vector3DMulS", host_vec4_mul_s, 3);
    PrsBindCSymbol("Vector3DDiv", host_vec4_div, 3);
    PrsBindCSymbol("Vector3DDivS", host_vec4_div_s, 3);
    PrsBindCSymbol("Vector3DMin", host_vec4_min, 3);
    PrsBindCSymbol("Vector3DMax", host_vec4_max, 3);
    PrsBindCSymbol("Vector3DNegate", host_vec4_negate, 2);
    PrsBindCSymbol("Vector3DNormalize", host_vec3_normalize, 2);
    PrsBindCSymbol("Vector3DDot", host_vec3_dot, 2);
    PrsBindCSymbol("Vector3DCross", host_vec3_cross, 3);
    PrsBindCSymbol("Matrix4DMulVector4D", host_mat4_mul_vector, 3);
    PrsBindCSymbol("Matrix4DMul", host_mat4_mul, 3);
    PrsBindCSymbol("Matrix4DTranspose", host_mat4_transpose, 2);
    PrsBindCSymbol("Matrix4DTranslationSet", host_mat4_translation_set, 4);
    PrsBindCSymbol("Matrix4DScaleSet", host_mat4_scale_set, 4);
    PrsBindCSymbol("ModU64", host_mod_u64, 2);
    PrsBindCSymbol("InU8", host_in_u8_cmos, 1);
    PrsBindCSymbol("OutU8", host_out_u8_cmos, 2);
    PrsBindCSymbol("SignI64", host_sign_i64, 1);
    PrsBindCSymbol("Abs", host_abs_f64, 1);
    PrsBindCSymbol("D3Add", host_d3_add, 3);
    PrsBindCSymbol("D3AddEqu", host_d3_add_equ, 2);
    PrsBindCSymbol("D3Copy", host_d3_copy, 2);
    PrsBindCSymbol("D3Cross", host_d3_cross, 3);
    PrsBindCSymbol("D3Dist", host_d3_dist, 2);
    PrsBindCSymbol("D3DistSqr", host_d3_dist_sqr, 2);
    PrsBindCSymbol("D3Div", host_d3_div, 3);
    PrsBindCSymbol("D3DivEqu", host_d3_div_equ, 2);
    PrsBindCSymbol("D3Dot", host_d3_dot, 2);
    PrsBindCSymbol("D3Equ", host_d3_equ, 4);
    PrsBindCSymbol("D3Mul", host_d3_mul, 3);
    PrsBindCSymbol("D3MulEqu", host_d3_mul_equ, 2);
    PrsBindCSymbol("D3Norm", host_d3_norm, 1);
    PrsBindCSymbol("D3NormSqr", host_d3_norm_sqr, 1);
    PrsBindCSymbol("D3Sub", host_d3_sub, 3);
    PrsBindCSymbol("D3SubEqu", host_d3_sub_equ, 2);
    PrsBindCSymbol("D3Unit", host_d3_unit, 1);
    PrsBindCSymbol("D3Zero", host_d3_zero, 1);
    PrsBindCSymbol("ToBool", host_to_bool, 1);
    PrsBindCSymbol("ToUpper", host_to_upper, 1);
    PrsBindCSymbol("CtrlAltCBSet", host_ctrl_alt_cb_set, 5);
    PrsBindCSymbol("SwapI64", host_swap, 2);
    PrsBindCSymbol("ZcGrRopEquU8NoClipping", host_gr_rop_equ_u8_with_font, 4);
    PrsBindCSymbol("sys_semas", guest_sys_semas, 0);
}

/* KMain publishes sys_task = Fs before starting StartOS. The direct probe
 * enters from the ARM64 bootstrap, so publish that exact prerequisite in the
 * probe's compiler namespace without changing ordinary runtime startup. */
static void stock_startos_probe_prepare(void) {
    if (!guest_task_bound)
        return;
    stock_startos_probe_sys_task = guest_fibers[guest_current].words;
    PrsBindCSymbol("sys_task", &stock_startos_probe_sys_task, 0);
    char breadcrumb[160];
    snprintf(breadcrumb, sizeof(breadcrumb),
             "stock-startos: KMain prerequisite sys_task=Fs seeded task=%p\n",
             stock_startos_probe_sys_task);
    zc_output(breadcrumb);
}

/* KernelB defines CCPU and CTask::gs. Initialize the CPU-0 view at either
 * header-loading boundary: the normal module loader or stock StartOS's
 * nested KernelB.HH include. */
static void guest_bind_cpu_structs(void) {
    CHashClass *cpu = (CHashClass *)HashFind("CCPU", Fs->hash_table,
                                              HTT_CLASS, 1);
    if (!cpu || cpu->sz <= 0 || cpu->sz > (1 << 20))
        zc_fail("invalid CCPU layout");
    CMemberLst *cpu_addr = MemberFind("addr", cpu);
    CMemberLst *cpu_num = MemberFind("num", cpu);
    CMemberLst *cpu_exec = MemberFind("executive_task", cpu);
    if (!task_field(cpu, "addr", 8, 0) ||
        !task_field(cpu, "num", 8, 8) ||
        !task_field(cpu, "executive_task", 8, -1) ||
        !task_field(cpu, "idle_task", 8, -1) ||
        !cpu_addr || !cpu_num || !cpu_exec)
        zc_fail("pinned CCPU layout mismatch");
    if (guest_cpu_struct_size != (size_t)cpu->sz) {
        free(guest_cpu_structs);
        guest_cpu_structs = calloc(128, (size_t)cpu->sz);
        guest_cpu_struct_size = guest_cpu_structs ? (size_t)cpu->sz : 0;
    } else {
        memset(guest_cpu_structs, 0, 128 * guest_cpu_struct_size);
    }
    if (!guest_cpu_structs)
        zc_fail("CCPU compatibility storage allocation failed");
    *(void **)guest_cpu_structs = guest_cpu_structs;
    *(int64_t *)((unsigned char *)guest_cpu_structs + cpu_num->off) = 0;
    *(void **)((unsigned char *)guest_cpu_structs + cpu_exec->off) =
        guest_fibers[0].words;
    *(void **)((unsigned char *)guest_fibers[0].words + guest_gs_off) =
        guest_cpu_structs;
    PrsBindCSymbol("cpu_structs", &guest_cpu_structs, 0);
    PrsBindCSymbol("ext", &guest_ext_table, 0);
}

static int execute_source(const char *path, const char *src);
static int load_source_path(const char *path, int merged, int recover);
static int64_t host_str_print_join(int64_t *a);

/* KernelB owns the stock framebuffer globals. The incremental desktop loader
 * binds them after loading that header; a nested StartOS include does not
 * return through load_source_path, so install the same live values at its
 * include boundary. */
static void guest_bind_framebuffer_globals(void) {
    guest_fb_width = zeal_fb_screen_width();
    guest_fb_height = zeal_fb_screen_height();
    guest_fb_pitch = zeal_fb_pitch_bytes();
    guest_fb_bpp = zeal_fb_bits_per_pixel();
    guest_fb_addr = zeal_fb_address();
    guest_text_globals[3] = guest_fb_addr;
    guest_text_globals[4] = guest_fb_height / 8;
    guest_text_globals[5] = guest_fb_width / 8;
    guest_text_globals[8] = (guest_fb_pitch / 4) * guest_fb_height;
    guest_text_globals[9] = guest_text_globals[8] * sizeof(uint32_t);
    PrsBindCSymbol("sys_framebuffer_addr", &guest_fb_addr, 0);
    PrsBindCSymbol("sys_framebuffer_width", &guest_fb_width, 0);
    PrsBindCSymbol("sys_framebuffer_height", &guest_fb_height, 0);
    PrsBindCSymbol("sys_framebuffer_pitch", &guest_fb_pitch, 0);
    PrsBindCSymbol("sys_framebuffer_bpp", &guest_fb_bpp, 0);
    memset(guest_fb_modes, 0, sizeof(guest_fb_modes));
    if (guest_fb_width <= UINT16_MAX && guest_fb_height <= UINT16_MAX) {
        guest_fb_modes[0].width = (uint16_t)guest_fb_width;
        guest_fb_modes[0].height = (uint16_t)guest_fb_height;
    }
    PrsBindCSymbol("sys_framebuffer_list", guest_fb_modes, 0);
}

/* A boot file such as StartOS.ZC includes KernelB.HH in the middle of its
 * source stream. Unlike load_source_path("/Kernel/KernelB.HH"), the lexer
 * does not return through that host loader, so its task ABI setup must run
 * when the nested header has actually been consumed. */
static void guest_include_file_end(CLexer *lex, CLexFile *file) {
    if (!file || !file->last || !file->filename)
        return;
    char path[128];
    if (normal_path(file->filename, path))
        return;
    /* The direct StartOS probe begins with raw source frames, before the
     * compiler's DolDoc reader is in the namespace. Once stock MakeDoc has
     * initialized the document types and routines, publish the same
     * DocCompiler reader used by the normal interactive source compiler.
     * This is probe setup only: it leaves the pinned StartOS and MakeSystem
     * sources unchanged, and lets later `$IB` records travel as binary lexer
     * tokens instead of disappearing as presentation markup. */
    if (stock_startos_probe_trace &&
        !strcmp(path, "System/DolDoc/MakeDoc.ZC") &&
        !HashFind("ArmDocIncludeNew", Fs->hash_table, HTT_FUN, 1)) {
        if (load_source_path("/System/DolDoc/DocCompiler.ZC", 0, 0))
            zc_fail("stock StartOS probe DocCompiler reader setup failed");
        zc_output("stock-startos: normal DolDoc source reader installed after MakeDoc\n");
    }
    if (!strcmp(path, "Kernel/KernelA.HH")) {
        /* StartOS includes KernelA in its own source stream, so the normal
         * module loader's ARM64 memory-map adapters are not run here. */
        if (!HashFind("MEM_E801", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<ARM64 E801 memory compatibility global>",
                           "extern U16 MEM_E801[2];");
        if (!HashFind("MEM_E820", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<ARM64 E820 memory compatibility global>",
                           "extern CMemE820 MEM_E820[256];");
        PrsBindCSymbol("MEM_E801", guest_mem_e801, 0);
        PrsBindCSymbol("MEM_E820", guest_mem_e820, 0);
    }
    if (!strcmp(path, "Kernel/KernelB.HH") && !guest_task_bound) {
        bind_guest_task();
        guest_context_attach_active_lex(lex);
        /* The direct probe starts before the stock KernelB task ABI exists.
         * KMain's `sys_task = Fs` must be applied after that ABI/global table
         * is available and before MakeSystem's first statement executes. */
        if (stock_startos_probe_trace)
            stock_startos_probe_prepare();
    }
    if (!strcmp(path, "Kernel/KernelB.HH")) {
        guest_bind_cpu_structs();
        guest_bind_framebuffer_globals();
        PrsBindCSymbol("sys_boot_src", &guest_boot_source, 0);
        /* The direct nested-header route must expose the same ARM64 memory
         * facts as load_source_path's KernelB post-load hook. */
        PrsBindCSymbol("mem_heap_base", &guest_mem_heap_base, 0);
        PrsBindCSymbol("mem_heap_limit", &guest_mem_heap_limit, 0);
        PrsBindCSymbol("mem_page_size", &guest_mem_page_size, 0);
        if (!HashFind("arm64_ttbr0_el1", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<ARM64 translation-state globals>",
                "extern U64 arm64_ttbr0_el1, arm64_ttbr1_el1, "
                "arm64_tcr_el1, arm64_mair_el1;");
        guest_arm64_capture_translation_state();
        PrsBindCSymbol("arm64_ttbr0_el1", &guest_arm64_translation_state[0], 0);
        PrsBindCSymbol("arm64_ttbr1_el1", &guest_arm64_translation_state[1], 0);
        PrsBindCSymbol("arm64_tcr_el1", &guest_arm64_translation_state[2], 0);
        PrsBindCSymbol("arm64_mair_el1", &guest_arm64_translation_state[3], 0);
        /* KernelB declares its typed U32 fill primitive as an external
         * assembly import. The staged desktop loader binds it on its path;
         * stock StartOS consumes KernelB as a nested include, so publish the
         * same safe ARM64 implementation at this include boundary. */
        PrsBindCSymbol("MemCompare", host_compare, 3);
        PrsBindCSymbol("MemCopy", host_copy, 3);
        PrsBindCSymbol("MemSet", host_set, 3);
        PrsBindCSymbol("MemSetI64", host_memset_i64, 3);
        PrsBindCSymbol("MemSetU16", host_memset_u16, 3);
        PrsBindCSymbol("MemSetU32", host_memset_u32, 3);
        PrsBindCSymbol("ClampI64", host_clamp_i64, 3);
        PrsBindCSymbol("DistSqrI64", host_dist_sqr_i64, 4);
        PrsBindCSymbol("SwapU16", host_swap_u16, 2);
    }
    /* Publish StreamDir before CompilerB.HH declares it. The outer startup
     * source may expand __DIR__ as soon as that header returns, so waiting
     * until the CompilerB EOF hook can leave the call site's import stale. */
    if (!strcmp(path, "Kernel/KernelA.HH"))
        PrsBindCSymbol("StreamDir", host_stream_dir, 0);
    if (!strcmp(path, "Kernel/KernelC.HH")) {
        /* StartOS loads KernelC.HH as a nested include. Rebind declarations
         * whose export stubs were published before the stock declarations
         * existed; those stubs otherwise remain null at the first call. */
        PrsBindCSymbol("Cd", host_cd, 2);
        PrsBindCSymbol("DirCur", host_dir_cur, 2);
        PrsBindCSymbol("CtrlAltCBSet", host_ctrl_alt_cb_set, 5);
        PrsBindCSymbol("LFBFlush", host_lfb_flush, 0);
        PrsBindCSymbol("HashTableNew", host_hash_table_new, 2);
        PrsBindCSymbol("HashTableDel", host_hash_table_del, 1);
        PrsBindCSymbol("HashTablePurge", host_hash_table_purge, 1);
        PrsBindCSymbol("HashFind", host_hash_find, 4);
        /* Hash.ZC is compiled by StartOS before the ordinary source-module
         * loader returns to install its KernelC extern adapters. */
        PrsBindCSymbol("HashSingleTableFind", host_hash_single_table_find, 4);
        PrsBindCSymbol("HashAdd", host_hash_add, 2);
        PrsBindCSymbol("StrNew", host_task_str_new, 2);
        /* KernelC introduces CTextGlobals after KernelB's framebuffer
         * contract. Match the incremental loader's early row/column view. */
        guest_text_globals[4] = guest_fb_height / 8;
        guest_text_globals[5] = guest_fb_width / 8;
        init_guest_gr_tables();
        guest_text_globals[6] = (uint64_t)(uintptr_t)guest_gr_font;
        guest_text_globals[7] = (uint64_t)(uintptr_t)guest_gr_aux_font;
        PrsBindCSymbol("text", guest_text_globals, 0);
        /* KGlobals owns this function-pointer global on stock x86. The
         * direct ARM64 startup path can encounter its KernelC declaration
         * before the normal module loader has allocated the backing slot. */
        PrsBindCSymbol("fp_set_std_palette", &guest_palette_restore_fn, 0);
        /* KernelC also declares the optional control updater as extern data.
         * StartOS consumes KernelC as a nested include, so the normal
         * load_source_path binding hook does not allocate its backing slot.
         * MakeCtrls later assigns &CtrlsUpdate through this global. */
        PrsBindCSymbol("fp_update_ctrls", &guest_fp_update_ctrls, 0);
        /* KernelC is first consumed as a nested include by StartOS, so the
         * path-based unit loader hook below does not run here. Install its
         * string extern adapters at this include boundary as well. */
        PrsBindCSymbol("StrNICompare", host_str_nicompare, 3);
        PrsBindCSymbol("StrICompare", host_str_icompare, 2);
        PrsBindCSymbol("StrIMatch", host_str_imatch, 2);
        PrsBindCSymbol("StrMatch", host_str_match, 2);
        PrsBindCSymbol("StrCompare", host_str_compare, 2);
        PrsBindCSymbol("StrNCompare", host_str_ncompare, 3);
        PrsBindCSymbol("StrCopy", host_str_copy, 2);
        /* Stock HeapLog calls MHeapCtrl during MakeSystem. KernelC's nested
         * include bypasses the path-based binding below, so attach the
         * managed-heap adapter as soon as the declaration is visible. */
        PrsBindCSymbol("MHeapCtrl", host_mheap_ctrl, 1);
        /* Match the ordinary KernelC module-loader compatibility binding. */
        PrsBindCSymbol("MemBIOSTotal", host_mem_bios_total, 0);
        if (stock_startos_probe_trace)
            PrsBindCSymbol("sys_os_version_str",
                           &guest_stock_startos_version, 0);
            /* KMain allocates and fills this table before StartOS. The
             * bootstrap compiler binding predates KGlobals and can be
             * shadowed by its declaration, so restore the initialized table
             * pointer at the KMain/StartOS boundary. */
            PrsBindCSymbol("pow10_I64", &pow10_I64_host, 0);
        PrsBindCSymbol("SoundReset", host_sound_reset, 0);
        /* KExterns imports throw during the direct StartOS path before the
         * regular loader reaches its late exception binding below. Refresh
         * KernelC's nested declaration here so formatter/runtime throws do
         * not call the stale unresolved import stub. */
        PrsBindCSymbol("throw", host_guest_throw, 2);
        PrsBindCSymbol("counts", &guest_counts, 0);
        /* StartOS consumes GrScreen.ZC before the staged TaskBridge module.
         * Publish the same isolated task-exception hooks early so unchanged
         * stock graphics code can compile its try/catch blocks in order. */
        execute_source("<ARM64 early guest exception bridge>",
            "extern U8 *ZcTryEnter(); extern U0 ZcTryLeave(); "
            "extern U0 ZcTryCatchEnd(); extern I64 AIWNIOS_SetJmp(U8 *pad); "
            "extern U0 ODEsUpdate(CTask *task); "
            "extern Bool ZcODEsUpdate(CTask *task);");
        PrsBindCSymbol("ZcTryEnter", host_sys_try, 0);
        PrsBindCSymbol("ZcTryLeave", host_sys_untry, 0);
        PrsBindCSymbol("ZcTryCatchEnd", host_end_catch, 0);
        PrsBindCSymbolNaked("AIWNIOS_SetJmp", zc_setjmp, 1);
        /* KernelB declares these math entry points before stock MakeSystem
         * loads Math.ZC. The hosted source bridge already provides the same
         * ARM64 implementations after TaskBridge, but startup needs them
         * when compiling Math.ZC itself. */
        PrsBindCSymbol("Arg", host_arg_f64, 2);
        PrsBindCSymbol("Ceil", host_ceil, 1);
        PrsBindCSymbol("Exp", host_exp, 1);
        PrsBindCSymbol("Floor", host_floor, 1);
        PrsBindCSymbol("Ln", host_ln, 1);
        PrsBindCSymbol("Log10", host_log10, 1);
        PrsBindCSymbol("Round", host_round_f64, 1);
        PrsBindCSymbol("Sign", host_sign_f64, 1);
        PrsBindCSymbol("Sqrt", host_sqrt, 1);
        PrsBindCSymbol("Sin", host_sin_f64, 1);
        PrsBindCSymbol("Cos", host_cos_f64, 1);
        PrsBindCSymbol("Sqr", host_sqr_f64, 1);
        PrsBindCSymbol("Yield", host_task_yield, 0);
        /* The ARM64 bootstrap's TaskBridge normally contributes these
         * x86-source compatibility macros. Stock StartOS compiles
         * System/Memory.ZC before that bridge is loaded, so publish the
         * same single-core interrupt-state mapping at the kernel header
         * boundary where later startup modules can use it. */
        execute_source("<ARM64 startup interrupt macros>",
            "#define CLI RFlagsSet(RFlagsGet & ~(1 << 9));\n"
            "#define PUSHFD RFlagsPush();\n"
            "#define POPFD RFlagsPop();\n"
            "#define PAUSE ;\n"
            "extern U0 RFlagsPush();\n"
            "extern U0 RFlagsPop();");
        PrsBindCSymbol("RFlagsPush", host_rflags_push, 0);
        PrsBindCSymbol("RFlagsPop", host_rflags_pop, 0);
        /* KMain loads Kernel/KDefine.ZC and calls SysDefinesLoad before it
         * enters StartOS. The direct StartOS probe runs inside a fresh
         * bootstrap session, so reproduce that pinned prerequisite here,
         * after the stock task ABI/header is available and before StartOS
         * resumes its first system modules. */
        if (stock_startos_probe_trace) {
            zc_output("stock-startos: loading pinned KMain define-list prerequisite\n");
            PrsBindCSymbol("Caller", host_stock_probe_caller, 1);
            PrsBindCSymbol("StrPrintJoin", host_str_print_join, 4);
            if (execute_source("<ARM64 startup MStrPrint bridge>",
                    "extern U8 *StrPrintJoin(U8 *dst, U8 *format, I64 argc, I64 *argv);\n"
                    "U8 *MStrPrint(U8 *format, ...) { return StrPrintJoin(NULL, format, argc, argv); }\n"))
                zc_fail("stock StartOS probe MStrPrint setup failed");
            if (load_source_path("/Kernel/KDefine.ZC", 0, 0) ||
                execute_source("<KMain SysDefinesLoad>", "SysDefinesLoad;"))
                zc_fail("stock StartOS probe KMain define-list setup failed");
            zc_output("stock-startos: KMain SysDefinesLoad completed\n");
            PrsBindCSymbol("HashRemDel",
                           host_stock_probe_unsupported_hash_rem_del, 3);
            PrsBindCSymbol("LXchgI64", host_stock_probe_lxchg_i64, 2);
            if (execute_source("<KMain kernel hash declaration>",
                    "extern U0 ClassMemberListDel(CHashSrcSym *entry);\n") ||
                load_source_path("/Kernel/KHashB.ZC", 0, 0))
                zc_fail("stock StartOS probe KMain hash setup failed");
            zc_output("stock-startos: pinned KMain KHashB loaded\n");
            /* KMain's Kernel.PRJ has already compiled these services before
             * it enters StartOS. Load the pinned implementations so the
             * direct source probe uses the same pre-StartOS namespace. */
            if (load_source_path("/Kernel/KExterns.ZC", 0, 0) ||
                load_source_path("/Kernel/KGlobals.ZC", 0, 0))
                zc_fail("stock StartOS probe extern/global prerequisites failed");
            /* The source definition in KGlobals replaces the header
             * binding. TimeCal and SleepUntil use the native counters. */
            PrsBindCSymbol("counts", &guest_counts, 0);
            /* KMain assigns its version strings after KGlobals and before
             * StartOS loads System/Define.ZC. Re-publish that same value now
             * that KGlobals has declared the storage; the earlier header
             * binding only covers the pre-KGlobals namespace. */
            PrsBindCSymbol("sys_os_version_str",
                           &guest_stock_startos_version, 0);
            /* Stock StrA.ZC includes an unconditional x86 asm block. The
             * direct ARM64 source probe cannot compile that file, so bind its
             * portable StrOcc service with the same implementation as stock
             * while retaining the pinned downstream sources unchanged. */
            PrsBindCSymbol("StrOcc", host_stock_probe_str_occ, 2);
            /* The standalone direct probe does not run KMain's table
             * allocation/initialization sequence. Bind stock Pow10I64 to the
             * initialized ARM64 runtime table before loading its consumers. */
            PrsBindCSymbol("Pow10I64", host_pow10_i64, 1);
            if (load_source_path("/Kernel/StrB.ZC", 0, 0) ||
                load_source_path("/Kernel/KDate.ZC", 0, 0) ||
                load_source_path("/Kernel/StrPrint.ZC", 0, 0) ||
                load_source_path("/Kernel/StrScan.ZC", 0, 0))
                zc_fail("stock StartOS probe extern/string/date prerequisites failed");
            zc_output("stock-startos: pinned KExterns, KGlobals, StrOcc and Pow10I64 bridges, StrB, KDate, StrPrint, StrScan loaded\n");
            if (execute_source("<ARM64 stock CMOS clock regression>",
                    "CDate cmos_test_now=Now();\n"
                    "CDateStruct cmos_test_parts;\n"
                    "Date2Struct(&cmos_test_parts,cmos_test_now);\n"
                    "if (cmos_test_parts.year<2000 || cmos_test_parts.year>2255 || "
                    "cmos_test_parts.mon<1 || cmos_test_parts.mon>12 || "
                    "cmos_test_parts.day_of_mon<1 || cmos_test_parts.day_of_mon>31 || "
                    "cmos_test_parts.hour>23 || cmos_test_parts.min>59 || "
                    "cmos_test_parts.sec>59) throw(0x434d4f31);\n"
                    "CDateStruct cmos_test_set;\n"
                    "MemSet(&cmos_test_set,0,sizeof(CDateStruct));\n"
                    "cmos_test_set.sec=30; cmos_test_set.min=34; "
                    "cmos_test_set.hour=12; cmos_test_set.day_of_week=4;\n"
                    "cmos_test_set.day_of_mon=29; cmos_test_set.mon=2; "
                    "cmos_test_set.year=24;\n"
                    "TimeSet(&cmos_test_set);\n"
                    "CDateStruct cmos_test_after;\n"
                    "Date2Struct(&cmos_test_after,Now());\n"
                    "if (cmos_test_after.year!=2024) "
                    "throw(0x43000000+cmos_test_after.year);\n"
                    "if (cmos_test_after.mon!=2) "
                    "throw(0x43100000+cmos_test_after.mon);\n"
                    "if (cmos_test_after.day_of_mon!=29) "
                    "throw(0x43200000+cmos_test_after.day_of_mon);\n"
                    "if (cmos_test_after.hour!=12) "
                    "throw(0x43300000+cmos_test_after.hour);\n"
                    "if (cmos_test_after.min!=34) "
                    "throw(0x43400000+cmos_test_after.min);\n"
                    "if (cmos_test_after.sec<30 || cmos_test_after.sec>35) "
                    "throw(0x43500000+cmos_test_after.sec);\n"
                    "CMOSRegWrite(CMOSR_STATUS_B,0);\n"
                    "cmos_test_set.sec=0x30; cmos_test_set.min=0x34; "
                    "cmos_test_set.hour=0x12; cmos_test_set.day_of_week=4;\n"
                    "cmos_test_set.day_of_mon=0x29; cmos_test_set.mon=0x02; "
                    "cmos_test_set.year=0x24;\n"
                    "TimeSet(&cmos_test_set);\n"
                    "Date2Struct(&cmos_test_after,Now());\n"
                    "if (cmos_test_after.year!=2024 || cmos_test_after.mon!=2 || "
                    "cmos_test_after.day_of_mon!=29 || cmos_test_after.hour!=12 || "
                    "cmos_test_after.min!=34 || cmos_test_after.sec<30 || "
                    "cmos_test_after.sec>35) throw(0x434d4200);\n"
                    "CMOSRegWrite(CMOSR_STATUS_B,CMOSF_BINARY);"))
                zc_fail("stock StartOS probe ARM64 CMOS clock regression failed");
            zc_output("stock-startos: KDate binary/BCD Now/Date2Struct/TimeSet CMOS regression passed\n");
            /* Normal desktop startup compiles TaskBridge after KernelC and
             * before MakeSystem reaches Win/WinMgr. Preserve that platform
             * prerequisite while exercising the unchanged pinned StartOS
             * source through its own nested include path. */
            if (load_source_path("/System/TaskBridge.ZC", 0, 0))
                zc_fail("stock StartOS probe task bridge load failed");
            zc_output("stock-startos: ARM64 TaskBridge loaded before MakeSystem\n");
            /* The source bundle extracts stock ExeCmdLine/UserTaskCont into
             * System/UserTask.ZC with only compiler entry points redirected
             * to the ARM64 bridge. MakeSystem executes DolDoc before the
             * later GUI-shell module list, so publish those stock loops now. */
            if (load_source_path("/System/UserTask.ZC", 0, 0))
                zc_fail("stock StartOS probe UserTask source load failed");
            zc_output("stock-startos: extracted stock UserTask loops loaded before MakeSystem\n");
            PrsBindCSymbol("Sleep", host_sleep, 1);
            PrsBindCSymbol("Kill", host_kill, 3);
            PrsBindCSymbol("Exit", host_task_exit, 0);
            /* KMain's normal kernel-project load publishes stock Dir before
             * UserStartUp enumerates Home. Load only that unchanged routine;
             * DiskDirB as a whole depends on drivers not initialized here. */
            if (load_source_path("/System/Dir.ZC", 0, 0))
                zc_fail("stock StartOS probe stock Dir source load failed");
            zc_output("stock-startos: extracted stock Dir loaded before MakeSystem\n");
            /* The cold route bypasses the normal terminal loader. Use the
             * same module order and safe message-queue bindings here. */
            if (load_source_path("/Kernel/SerialDev/Message.ZC", 0, 0) ||
                load_source_path("/Kernel/Job.ZC", 0, 0))
                zc_fail("stock StartOS probe Message/Job source load failed");
            if (load_source_path("/Kernel/KeyDev.ZC", 0, 0))
                zc_fail("stock StartOS probe KeyDev load failed");
            if (execute_source("<KMain KeyDevInit>", "KeyDevInit;"))
                zc_fail("stock StartOS probe KeyDevInit failed");
            zc_output("stock-startos: pinned KeyDev loaded before MakeSystem\n");
            if (load_source_path("/Kernel/KMathB.ZC", 0, 0))
                zc_fail("stock StartOS probe KMathB source load failed");
            if (load_source_path("/System/StockPromptDisplay.ZC", 0, 0))
                zc_fail("stock StartOS probe prompt display load failed");
        }
        if (stock_startos_probe_trace) {
            CHashFun *cd = (CHashFun *)HashFind("Cd", Fs->hash_table,
                                                HTT_FUN, 1);
            char breadcrumb[192];
            snprintf(breadcrumb, sizeof(breadcrumb),
                     "stock-startos: KernelC Cd=%p argc=%lld type=%llx flags=%x native=%d\n",
                     cd ? cd->fun_ptr : NULL,
                     (long long)(cd ? cd->argc : -1),
                     (unsigned long long)(cd ? cd->base.base.type : 0),
                     cd ? cd->base.flags : 0,
                     cd && (cd->base.flags & CLSF_NATIVE_BINDING) != 0);
            zc_output(breadcrumb);
        }
    }
    if (!strcmp(path, "Compiler/CompilerB.HH")) {
        guest_bind_stream_dir();
    }
}

/* Keep the last compiled function in the calling guest task, as COCCompile
 * does upstream. Aiwnios CHashFun is a different layout: publish a stable,
 * task-owned pinned-size view with the fields needed by LastFun and callers
 * inspecting its name/arity/code. The remaining compiler metadata is not
 * implemented by this view and must not point at incompatible native data. */
static void guest_function_complete(CHashFun *fun) {
    if (!guest_task_bound)
        return;
    struct guest_fiber *f = &guest_fibers[guest_current];
    unsigned char *mirror = __AIWNIOS_CAlloc(guest_fun_size, &f->heap_owner);
    *(char **)(mirror + guest_fun_name_off) = fun->base.base.str;
    *(uint32_t *)(mirror + guest_fun_type_off) = 0x40; /* pinned HTT_FUN */
    *(uint16_t *)(mirror + guest_fun_flags_off) =
        (fun->base.flags & CLSF_VARGS) ? 1u << 14 : 0;
    *(uint32_t *)(mirror + guest_fun_argc_off) = (uint32_t)fun->argc;
    *(void **)(mirror + guest_fun_code_off) = fun->fun_ptr;
    *(void **)((unsigned char *)f->words + guest_last_fun_off) = mirror;
}
static int64_t host_last_fun(int64_t *a) {
    if (!guest_task_bound)
        return 0;
    unsigned char *fun = *(unsigned char **)(
        (unsigned char *)guest_fibers[guest_current].words + guest_last_fun_off);
    if (!fun)
        return 0;
    void *entry = *(void **)(fun + guest_fun_code_off);
    if (!entry)
        return 0;
    if (a[0] < 0 || a[0] > 1024 || (a[0] && !a[1])) {
        zc_output("LastFun requires 0..1024 raw argument words\n");
        return 0;
    }
    /* Like the pinned assembly, this forwards raw words, not type-converted
     * values or default arguments. Variadic entries take explicit argc/argv
     * words. The caller must match the compiled function's ABI. Aiwnios also
     * returns F64 bits in X0, preserving LastFun's I64 return contract. */
    return TempleOS_CallN((void (*)(void))entry, a[0], (int64_t *)(uintptr_t)a[1]);
}

/* Guest CCompCtrl objects retain the pinned layout, while the native parser
 * owns its separate CCmpCtrl. Only the queue, flags, opts, error count and
 * include-file metadata are exposed here; native IR/hash fields are not cast
 * to the incompatible upstream compiler structures. */
static void **user_doc_state(CLexFile *file);
static void user_doc_include(CLexer *lex, CLexFile *file, int64_t size);
static void guest_include_file_end(CLexer *lex, CLexFile *file);
static void guest_context_attach_active_lex(CLexer *lex);
static int64_t host_stream_dir(int64_t *a);
static void guest_parser_warning(CLexer *lex, const char *message) {
    char output[STR_LEN + 192];
    snprintf(output, sizeof(output), "WARN:%s:%d:%d %s\n",
             lex->file ? lex->file->filename : "<eof>",
             lex->file ? (int)lex->file->ln + 1 : 0,
             lex->file ? (int)lex->file->col + 1 : 0, message);
    zc_output(output);
    if (guest_task_bound) {
        struct guest_fiber *f = &guest_fibers[guest_current];
        /* The GUI shell already captures zc_output. Calling its document
         * writer during parsing can yield before compiler rollback finishes. */
        if (f->user_output_suppressed)
            return;
        /* ExeFile2 runs outside user_compiler_step's deferred diagnostics. */
        if (!f->user_diagnostic_active && f->user_output_writer) {
            FFI_CALL_TOS_2(f->user_output_writer, (int64_t)(uintptr_t)output,
                           (int64_t)(uintptr_t)f->words);
            return;
        }
    }
    guest_task_text_output(output);
}
static unsigned char *guest_context_new(int64_t flags) {
    struct guest_fiber *f = &guest_fibers[guest_current];
    unsigned char *head = (unsigned char *)f->words + guest_next_cc_off;
    unsigned char *tail = *(unsigned char **)(head + 8);
    unsigned char *cc = __AIWNIOS_CAlloc(guest_cc_size, &f->heap_owner);
    *(void **)cc = head;
    *(void **)(cc + 8) = tail;
    *(void **)tail = cc;
    *(void **)(head + 8) = cc;
    *(int64_t *)(cc + guest_cc_flags_off) = flags | 0x008;
    /* CompCtrlNew's defaults, inherited only from this task's outer cc. */
    *(int64_t *)(cc + guest_cc_opts_off) = tail == head ? (1 << 2) | (1 << 5)
        : *(int64_t *)(tail + guest_cc_opts_off);
    return cc;
}
static void *guest_prompt_context(void) {
    if (!guest_task_bound)
        return NULL;
    struct guest_fiber *f = &guest_fibers[guest_current];
    if (!f->prompt_cc)
        f->prompt_cc = guest_context_new(0x001 | 0x002 | 0x004);
    return f->prompt_cc;
}
static void guest_context_files_clear(unsigned char *cc) {
    unsigned char **head = (unsigned char **)(cc + guest_cc_files_off);
    while (*head) {
        unsigned char *file = *head;
        *head = *(unsigned char **)file;
        free(*(void **)(file + guest_lex_name_off));
        free(*(void **)(file + guest_lex_start_off));
        free(file);
    }
}
static void guest_context_sync(CLexer *lex) {
    CLexFile *current_file = lex ? lex->file : NULL;
    int trace_startos_include = stock_startos_probe_trace && current_file &&
        current_file->filename &&
        strstr(current_file->filename, "MakeSystem.ZC") != NULL;
    if (stock_startos_probe_trace &&
        (stock_startos_probe_trace_count < 1024 || trace_startos_include)) {
        char breadcrumb[320];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: context-sync %s:%lld token=%lld name=%s\n",
                 current_file && current_file->filename ? current_file->filename : "<unknown>",
                 (long long)(current_file ? current_file->ln + 1 : 0),
                 (long long)(lex ? lex->cur_tok : 0),
                 lex ? lex->string : "");
        zc_output(breadcrumb);
        stock_startos_probe_trace_count++;
    }
    if (!guest_task_bound || !guest_fibers[guest_current].source_context)
        return;
    unsigned char *cc = guest_fibers[guest_current].source_context->mirror;
    guest_context_files_clear(cc);
    unsigned char **next = (unsigned char **)(cc + guest_cc_files_off);
    int depth = -1;
    for (CLexFile *file = lex->file; file; file = file->last)
        depth += !!file->is_file;
    for (CLexFile *file = lex->file; file; file = file->last) {
        unsigned char *mirror = __AIWNIOS_CAlloc(guest_lex_size,
            &guest_fibers[guest_current].heap_owner);
        *(void **)(mirror + guest_lex_buf_off) = file->text;
        *(void **)(mirror + guest_lex_ptr_off) = file->text + (file->port_read ? 0 : file->pos);
        *(int64_t *)(mirror + guest_lex_line_off) = file->ln + 1;
        *(int64_t *)(mirror + guest_lex_flags_off) = file->port_read ? 1 : file->is_file ? 0 : 2;
        if (file->port_read) {
            /* The reader's private data starts with its original document
             * and current entry, used by ExeCmdLine's source-aware title. */
            void **input = user_doc_state(file);
            *(void **)(mirror + guest_lex_doc_off) = input[0];
            *(void **)(mirror + guest_lex_entry_off) = input[1];
        }
        *(void **)(mirror + guest_lex_name_off) =
            __AIWNIOS_StrDup(file->filename, &guest_fibers[guest_current].heap_owner);
        *(int32_t *)(mirror + guest_lex_depth_off) = depth < 0 ? 0 : depth;
        /* ExeCmdLine copies STR_LEN-1 bytes for the title, even for a short
         * final line. Give it padded task-owned storage, never an unchecked
         * pointer into the lexer's possibly tiny input allocation. */
        char *line = __AIWNIOS_CAlloc(STR_LEN, &guest_fibers[guest_current].heap_owner);
        size_t start = file->port_read ? 0 : file->pos;
        while (start && file->text[start - 1] != '\n') start--;
        for (size_t i = 0; i < STR_LEN - 1 && file->text[start + i] &&
                           file->text[start + i] != '\n'; i++)
            line[i] = file->text[start + i];
        *(void **)(mirror + guest_lex_start_off) = line;
        depth -= !!file->is_file;
        *next = mirror;
        next = (unsigned char **)mirror;
    }
    if (trace_startos_include) {
        unsigned char *task_words = (unsigned char *)guest_fibers[guest_current].words;
        unsigned char *last_cc = *(unsigned char **)(task_words + guest_last_cc_off);
        unsigned char *stack = last_cc ? *(unsigned char **)(last_cc + guest_cc_files_off) : NULL;
        char breadcrumb[384];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: MakeSystem context task=%p last_cc=%p stack=%p first=%s parent=%s\n",
                 (void *)task_words, (void *)last_cc, (void *)stack,
                 stack && *(char **)(stack + guest_lex_name_off) ?
                     *(char **)(stack + guest_lex_name_off) : "<null>",
                 stack && *(void **)stack && *(char **)(*(void **)stack + guest_lex_name_off) ?
                     *(char **)(*(void **)stack + guest_lex_name_off) : "<null>");
        zc_output(breadcrumb);
        CHashFun *stream_dir = (CHashFun *)HashFind("StreamDir", Fs->hash_table,
                                                    HTT_FUN, 1);
        CHashFun *cd = (CHashFun *)HashFind("Cd", Fs->hash_table, HTT_FUN, 1);
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: MakeSystem symbols StreamDir=%p argc=%lld Cd=%p argc=%lld flags=%x native=%d\n",
                 stream_dir ? stream_dir->fun_ptr : NULL,
                 (long long)(stream_dir ? stream_dir->argc : -1),
                 cd ? cd->fun_ptr : NULL,
                 (long long)(cd ? cd->argc : -1),
                 cd ? cd->base.flags : 0,
                 cd && (cd->base.flags & CLSF_NATIVE_BINDING) != 0);
        zc_output(breadcrumb);
    }
}
/* StartOS.ZC starts executing before KernelB.HH binds the task ABI. When that
 * nested include finishes, attach the still-active source lexer to the new
 * task's CCompCtrl mirror so stock StreamDir() can walk its include stack. */
static void guest_context_attach_active_lex(CLexer *lex) {
    struct source_context *context = guest_active_source_context;
    if (!guest_task_bound || !lex || !context || context->mirror ||
        guest_active_compile_lex != lex)
        return;
    if (context->interactive && !context->owned) {
        /* The boot path is noninteractive. Do not attach a prompt compiler
         * whose lifetime is managed by the command editor. */
        return;
    }
    struct guest_fiber *f = &guest_fibers[guest_current];
    context->previous = f->source_context;
    context->owned = 1;
    context->mirror = guest_context_new(context->flags);
    context->previous_last_cc = *(unsigned char **)(
        (unsigned char *)f->words + guest_last_cc_off);
    *(unsigned char **)((unsigned char *)f->words + guest_last_cc_off) =
        context->mirror;
    f->source_context = context;
    lex->port_options = (int64_t *)(context->mirror + guest_cc_opts_off);
    lex->port_cc_flags = (int64_t *)(context->mirror + guest_cc_flags_off);
    lex->port_sync = guest_context_sync;
    lex->port_warning = guest_parser_warning;
    guest_context_sync(lex);
}
/* PrsBindCSymbol intentionally preserves an already-compiled guest body. In
 * the boot environment StreamDir can already exist, but that stock body reads
 * Fs->last_cc through the x86 compiler-task layout. Replace it with the ARM64
 * active-lexer bridge so __DIR__ works in startup #exe streams too. */
static void guest_bind_stream_dir(void) {
    PrsBindCSymbol("StreamDir", host_stream_dir, 0);
    if (stock_startos_probe_trace) {
        CHashFun *fun = (CHashFun *)HashFind("StreamDir", Fs->hash_table,
                                             HTT_FUN, 1);
        char breadcrumb[192];
        snprintf(breadcrumb, sizeof(breadcrumb),
                 "stock-startos: StreamDir bind entry=%p argc=%lld flags=%x native=%d\n",
                 fun ? fun->fun_ptr : NULL,
                 (long long)(fun ? fun->argc : -1),
                 fun ? fun->base.flags : 0,
                 fun && (fun->base.flags & CLSF_NATIVE_BINDING) != 0);
        zc_output(breadcrumb);
    }
}
static void guest_context_enter(struct source_context *context, CLexer *lex,
                                int interactive, int64_t flags) {
    memset(context, 0, sizeof(*context));
    context->global_previous = guest_active_source_context;
    guest_active_source_context = context;
    context->flags = flags;
    context->interactive = interactive;
    context->owned = !interactive;
    if (!guest_task_bound)
        return;
    struct guest_fiber *f = &guest_fibers[guest_current];
    context->previous = f->source_context;
    context->owned = !interactive || context->previous != NULL || f->user_compilers != NULL;
    /* Legacy `zc` commands entered by the line editor are statements of the
     * same interactive session. Their temporary compiler inherits its flags
     * and exports committed option changes back to the waiting source cc. */
    if (interactive && !context->previous && f->user_compilers) {
        unsigned char *head = (unsigned char *)f->words + guest_next_cc_off;
        unsigned char *tail = *(unsigned char **)(head + 8);
        if (tail != head) context->option_target = tail;
    }
    context->mirror = context->owned ? guest_context_new(flags) : guest_prompt_context();
    context->previous_last_cc = *(unsigned char **)(
        (unsigned char *)f->words + guest_last_cc_off);
    *(unsigned char **)((unsigned char *)f->words + guest_last_cc_off) =
        context->mirror;
    f->source_context = context;
    lex->port_options = (int64_t *)(context->mirror + guest_cc_opts_off);
    lex->port_cc_flags = (int64_t *)(context->mirror + guest_cc_flags_off);
    lex->port_sync = guest_context_sync;
    lex->port_warning = guest_parser_warning;
    guest_context_sync(lex);
}
static void guest_context_leave(struct source_context *context) {
    guest_active_source_context = context->global_previous;
    if (!context->mirror)
        return;
    struct guest_fiber *f = &guest_fibers[guest_current];
    *(unsigned char **)((unsigned char *)f->words + guest_last_cc_off) =
        context->previous_last_cc;
    if (context->option_target)
        *(int64_t *)(context->option_target + guest_cc_opts_off) =
            *(int64_t *)(context->mirror + guest_cc_opts_off);
    guest_context_files_clear(context->mirror);
    if (context->owned) {
        unsigned char *next = *(unsigned char **)context->mirror;
        unsigned char *last = *(unsigned char **)(context->mirror + 8);
        *(void **)last = next;
        *(void **)(next + 8) = last;
        free(context->mirror);
    }
    f->source_context = context->previous;
}

/* Parsing/emission cannot yield. Keep a statement checkpoint outside the
 * managed heaps: parser failures can leave half-built hash entries, changed
 * existing externs and freed/reused allocations. Restoring both arenas also
 * restores those links and import patches. Commit before running emitted
 * code, so prior statements and other tasks' runtime work are never undone.
 * This costs 224 MiB of fixed recovery storage; boot module loading does not
 * take checkpoints. Only one parser can own this buffer on CPU 0. */
static unsigned char compiler_saved_data[DATA_BYTES] __attribute__((aligned(16)));
static unsigned char compiler_saved_code[CODE_BYTES] __attribute__((aligned(16)));
static CTask compiler_saved_task;
static int compiler_saved_switch_depth, compiler_saved_fun_depth;
static size_t compiler_saved_bytes[2];
static struct block *compiler_saved_free_heads[2];
static uintptr_t compiler_saved_sp;
static void *compiler_saved_last_fun;
static struct guest_exception *compiler_saved_except_top, *compiler_saved_except_caught;
static int64_t compiler_saved_except_ch;
static uint8_t compiler_saved_catch_except;
static int64_t compiler_saved_heap_used[3 + 3 * GUEST_TASKS];
static CHeapCtrl *compiler_checkpoint_heap(unsigned i) {
    if (i == 0) return &data_heap;
    if (i == 1) return &code_heap;
    if (i == 2) return &guest_stack_heap;
    i -= 3;
    struct guest_fiber *f = &guest_fibers[i / 3];
    if (i % 3 == 0) return &f->heap_owner;
    if (i % 3 == 1) return &f->compiler_heap;
    return &f->compiler_code_heap;
}
static void compiler_checkpoint_save(void) {
    __asm__ volatile("mov %0, sp" : "=r"(compiler_saved_sp));
    for (unsigned a = 0; a < 2; a++) {
        compiler_saved_free_heads[a] = arena_free_heads[a];
        size_t span = 0;
        struct block *previous = NULL;
        size_t blocks = 0;
        uintptr_t base = (uintptr_t)arenas[a];
        uintptr_t limit = base + (a ? CODE_BYTES : DATA_BYTES);
        for (struct block *b = arenas[a]; b; b = b->next) {
            uintptr_t address = (uintptr_t)b;
            if (++blocks > (a ? CODE_BYTES : DATA_BYTES) / sizeof(*b) ||
                address < base || address > limit - sizeof(*b) ||
                b->magic != BLOCK_MAGIC || b->prev != previous ||
                b->size > (a ? CODE_BYTES : DATA_BYTES) ||
                address + sizeof(*b) + b->size > limit ||
                (b->next && (uintptr_t)b->next != address + sizeof(*b) + b->size)) {
                zc_fail("allocator block chain invalid during compiler checkpoint");
            }
            span = (unsigned char *)(b + 1) - (unsigned char *)arenas[a] +
                   (b->used ? b->size : 0);
            previous = b;
        }
        /* Include every existing block header and live payload. The last
         * free block's unused tail cannot affect the restored allocation
         * chain, so copying those bytes serves no recovery purpose. */
        compiler_saved_bytes[a] = span;
        memcpy(a ? compiler_saved_code : compiler_saved_data, arenas[a], span);
    }
    memcpy(&compiler_saved_task, Fs, sizeof(compiler_saved_task));
    compiler_saved_last_fun = guest_task_bound
        ? *(void **)((unsigned char *)guest_fibers[guest_current].words + guest_last_fun_off)
        : NULL;
    if (guest_task_bound) {
        struct guest_fiber *f = &guest_fibers[guest_current];
        compiler_saved_except_top = f->except_top;
        compiler_saved_except_caught = f->except_caught;
        compiler_saved_except_ch = *(int64_t *)((unsigned char *)f->words + guest_except_ch_off);
        compiler_saved_catch_except = *(uint8_t *)((unsigned char *)f->words + guest_catch_except_off);
    }
    compiler_saved_switch_depth = aiwnios_switch_depth;
    compiler_saved_fun_depth = aiwnios_fun_depth;
    for (unsigned i = 0; i < 3 + 3 * GUEST_TASKS; i++)
        compiler_saved_heap_used[i] = compiler_checkpoint_heap(i)->used_u8s;
}
static void compiler_checkpoint_restore(void) {
    size_t copied = 0;
    /* A custom fiber stack is allocated in the data arena. Restoring its
     * payload would overwrite live native/JIT frames, including this one.
     * Walk the saved headers, retaining stack contents while restoring all
     * allocator metadata and compiler/application allocations around them. */
    for (struct block *b = (struct block *)compiler_saved_data; b;) {
        size_t offset = (unsigned char *)b - compiler_saved_data;
        uintptr_t payload_address = (uintptr_t)data_arena + offset + sizeof(*b);
        int active_stack = compiler_saved_sp >= payload_address &&
                           compiler_saved_sp - payload_address < b->size;
        if (b->used && (b->owner == &guest_stack_heap || active_stack)) {
            size_t payload = offset + sizeof(*b);
            memcpy(data_arena + copied, compiler_saved_data + copied,
                   payload - copied);
            copied = payload + b->size;
        }
        b = b->next ? (struct block *)(compiler_saved_data +
             ((unsigned char *)b->next - data_arena)) : NULL;
    }
    memcpy(data_arena + copied, compiler_saved_data + copied,
           compiler_saved_bytes[0] - copied);
    memcpy(code_arena, compiler_saved_code, compiler_saved_bytes[1]);
    arena_free_heads[0] = compiler_saved_free_heads[0];
    arena_free_heads[1] = compiler_saved_free_heads[1];
    for (unsigned a = 0; a < 2; a++) {
        arena_used_bytes[a] = 0;
        for (struct block *b = arenas[a]; b; b = b->next)
            if (b->used)
                arena_used_bytes[a] += b->size;
    }
    sync_guest_system_pools();
    memcpy(Fs, &compiler_saved_task, sizeof(compiler_saved_task));
    if (guest_task_bound)
        *(void **)((unsigned char *)guest_fibers[guest_current].words + guest_last_fun_off) =
            compiler_saved_last_fun;
    if (guest_task_bound) {
        struct guest_fiber *f = &guest_fibers[guest_current];
        f->except_top = compiler_saved_except_top;
        f->except_caught = compiler_saved_except_caught;
        *(int64_t *)((unsigned char *)f->words + guest_except_ch_off) = compiler_saved_except_ch;
        *(uint8_t *)((unsigned char *)f->words + guest_catch_except_off) = compiler_saved_catch_except;
    }
    aiwnios_switch_depth = compiler_saved_switch_depth;
    aiwnios_fun_depth = compiler_saved_fun_depth;
    for (unsigned i = 0; i < 3 + 3 * GUEST_TASKS; i++) {
        CHeapCtrl *h = compiler_checkpoint_heap(i);
        h->used_u8s = compiler_saved_heap_used[i];
        sync_guest_heap(h);
    }
    __clear_cache(code_arena, code_arena + sizeof(code_arena));
}
static void compiler_source_cleanup(CCmpCtrl *cc, CLexer *lex) {
    CodeCtrlPop(cc);
    CmpCtrlDel(cc);
    /* Includes and macro expansions can belong to Fs's heap rather than
     * lex->hc. A failed parse has not consumed their normal EOF cleanup. */
    while (lex->file) {
        CLexFile *file = lex->file;
        lex->file = file->last;
        if (file->port_close)
            file->port_close(file);
        free(file->text);
        free(file->dir);
        free(file->filename);
        free(file);
    }
    LexerDel(lex);
}
struct source_execution {
    struct guest_unwind unwind;
    CLexer *lex;
    CCmpCtrl *cc;
    struct source_context context;
    char *volatile code;
    int previous_compiling;
    int registered;
    int64_t early_options;
    CLexer *previous_active_lex;
    CCmpCtrl *previous_active_cc;
};
static void source_execution_cleanup(struct guest_unwind *scope) {
    struct source_execution *execution = (struct source_execution *)scope;
    guest_task_exe_active = execution->previous_compiling;
    guest_active_compile_lex = execution->previous_active_lex;
    guest_active_compile_cc = execution->previous_active_cc;
    free(execution->code);
    guest_context_leave(&execution->context);
    compiler_source_cleanup(execution->cc, execution->lex);
}
static void source_execution_leave(struct source_execution *execution) {
    if (execution->registered)
        guest_unwind_leave(&execution->unwind);
    else
        source_execution_cleanup(&execution->unwind);
}
/* recover: 0 = boot/fatal parser, 1 = ExePutS Compiler/Break catch,
 *          2 = ExePutS2, restoring native parser state before guest rethrow. */
static int64_t execute_source_mode(const char *path, const char *src,
                                   int return_expr, int record_answer,
                                   const char *initial_dir, int64_t guest_flags, int just_load,
                                   int recover, int *error) {
    CLexer *lex = LexerNew((char *)path, (char *)src);
    lex->port_include = user_doc_include;
    lex->port_file_end = guest_include_file_end;
    lex->port_exec = guest_source_exec_trace;
    lex->file->is_file = 1;
    char dir[128];
    if (normal_path(path, dir))
        zc_fail("source path too long");
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    else
        strcpy(dir, !strncmp(path, "disk:", 5) ? "disk:" : ".");
    if (initial_dir || path[0] == '<') {
        const char *source_dir = initial_dir ? initial_dir : guest_current_dir();
        if (strlen(source_dir) >= sizeof(dir))
            zc_fail("current directory is too long");
        strcpy(dir, source_dir);
    }
    lex->file->dir = __AIWNIOS_StrDup(dir, NULL);
    /* ExePutS and interactive text execute Cd between statements. Actual
     * include files retain their own source directory in the lexer stack. */
    if (initial_dir || path[0] == '<') {
        lex->file->port_dir = guest_current_dir;
        lex->port_defer_statement_lex = 1;
    }
    /* load_source_path is also used by the disposable cold-start probe to
     * compile real files directly. Once the guest has initialized its
     * document input hooks, direct file loads must use the same DolDoc stream
     * adapter as `#include` and the interactive compiler. Otherwise inline
     * records such as `$IB` are mistaken for display-only markup and vanish
     * from function arguments. Keep early KMain sources on raw text until the
     * stock reader is actually present. */
    if (path[0] == '/' && lex->file && lex->file->text)
        user_doc_include(lex, lex->file, (int64_t)strlen(lex->file->text));
    CCmpCtrl *cc = CmpCtrlNew(lex);
    cc->flags |= CCF_STRINGS_ON_HEAP;
    CodeCtrlPush(cc);
    struct source_execution execution = {
        .lex = lex, .cc = cc, .previous_compiling = guest_task_exe_active,
        .registered = guest_task_bound, .previous_active_lex = guest_active_compile_lex,
        .previous_active_cc = guest_active_compile_cc, .early_options = 0x24
    };
    guest_active_compile_lex = lex;
    guest_active_compile_cc = cc;
    guest_context_enter(&execution.context, lex, !strcmp(path, "<shell>"), guest_flags);
    /* Before KernelA.HH binds the guest task layout, stock startup still calls
     * Option immediately. Keep that compiler state on this execution's stack;
     * it remains alive through the compiled source's execution. */
    if (!lex->port_options)
        lex->port_options = &execution.early_options;
    lex->port_fun_complete = guest_function_complete;
    int previous_compiling = guest_task_exe_active;
    int started = 0;
    int64_t result = 0;
    if (error)
        *error = 0;
    jmp_buf landing;
    if (execution.registered) {
        guest_unwind_enter(&execution.unwind, source_execution_cleanup, &landing);
        if (setjmp(landing)) {
            int64_t code = execution.unwind.exception;
            lex->port_statement_depth = 0;
            lex->port_lex_pending = 0;
            source_execution_leave(&execution);
            guest_unwind_flags(&execution.unwind);
            if (recover == 1 && (code == GUEST_EXCEPT_COMPILER || code == GUEST_EXCEPT_BREAK)) {
                guest_unwind_handled(&execution.unwind, code);
                if (error) *error = 1;
                return 0;
            }
            guest_raise(code);
        }
    }
    for (;;) {
        CLexFile *statement_file = lex->file;
        int64_t statement_line = statement_file ? statement_file->ln + 1 : 0;
        if (recover) {
            compiler_checkpoint_save();
            if (setjmp(compiler_recovery_guard)) {
                compiler_recovery_active = 0;
                lex->port_statement_depth = 0;
                lex->port_lex_pending = 0;
                compiler_checkpoint_restore();
                guest_task_exe_active = previous_compiling;
                int64_t code = compiler_recovery_exception;
                if (execution.context.mirror)
                    (*(int64_t *)(execution.context.mirror + guest_cc_errors_off))++;
                source_execution_leave(&execution);
                if (execution.registered)
                    guest_unwind_flags(&execution.unwind);
                compiler_recovery_errors++;
                if (error)
                    *error = 1;
                zc_output("zc: compile failed; current statement discarded\n");
                if (recover == 2 || (code != GUEST_EXCEPT_COMPILER && code != GUEST_EXCEPT_BREAK))
                    guest_raise(code);
                if (execution.registered)
                    guest_unwind_handled(&execution.unwind, code);
                return 0;
            }
            compiler_recovery_active = 1;
        }
        guest_task_exe_active = 1;
        if (!started) {
            Lex(lex);
            started = 1;
        } else if (lex->port_lex_pending) {
            lex->port_lex_pending = 0;
            Lex(lex);
        }
        int statement_ok = PrsStmt(cc);
        if (!statement_ok) {
            if (lex->cur_tok) {
                printf("zc: unconsumed token=%ld at %s:%ld:%ld name=%s\n",
                       (long)lex->cur_tok, lex->file ? lex->file->filename : "<eof>",
                       lex->file ? (long)lex->file->ln + 1 : 0,
                       lex->file ? (long)lex->file->col + 1 : 0, lex->string);
                AIWNIOS_throw(0);
            }
            compiler_recovery_active = 0;
            guest_task_exe_active = previous_compiling;
            break;
        }
        CRPN *first = (CRPN *)cc->code_ctrl->ir_code->next;
        int has_statement = first != (CRPN *)cc->code_ctrl->ir_code &&
                            first->type != IC_NOP;
        int explicit_return = first != (CRPN *)cc->code_ctrl->ir_code &&
                              first->type == IC_RET;
        int64_t raw_type = RT_U0;
        if ((record_answer || return_expr) && first != (CRPN *)cc->code_ctrl->ir_code) {
            if (first->type == IC_RET)
                first = (CRPN *)first->base.next;
            if (first != (CRPN *)cc->code_ctrl->ir_code && first->type != IC_NOP)
                raw_type = AssignRawTypeToNode(cc, first);
        }
        /* The Aiwnios file loader discards each top-level expression. ExePrint
         * returns its last value, so give each TaskExe statement a return.
         * Definition-only and control-flow statements supply no expression
         * operand. Wrapping a final IC_LABEL in IC_RET consumes that label,
         * leaving its branches unbound. Explicit returns already have RET. */
        if (return_expr && !explicit_return && raw_type > RT_UNDEF) {
            CRPN *ret = __AIWNIOS_CAlloc(sizeof(*ret), NULL);
            ret->type = IC_RET;
            QueIns((CQue *)ret, cc->code_ctrl->ir_code);
        }
        char *code = Compile(cc, NULL, NULL, NULL);
        execution.code = code;
        compiler_recovery_active = 0;
        guest_task_exe_active = previous_compiling;
        if (code) {
            /* The first stock MakeSystem statement executes after a very
             * large header sequence, which can exhaust the ordinary startup
             * breadcrumb budget. Keep a small, opt-in callsite dump so a
             * synchronous fault can be mapped back to the generated JIT
             * instructions rather than inferred from the nearest symbol. */
            int trace_make_system = 0;
            for (CLexFile *frame = lex->file; frame; frame = frame->last) {
                if (frame->filename && strstr(frame->filename, "MakeSystem.ZC")) {
                    trace_make_system = 1;
                    break;
                }
            }
            if (stock_startos_probe_trace && has_statement &&
                trace_make_system) {
                char breadcrumb[512];
                size_t used = (size_t)snprintf(
                    breadcrumb, sizeof(breadcrumb),
                    "stock-startos: MakeSystem JIT code=%p line=%lld words=",
                    (void *)code, (long long)statement_line);
                const uint32_t *words = (const uint32_t *)(const void *)code;
                for (unsigned i = 0; i < 12 && used < sizeof(breadcrumb); i++) {
                    int n = snprintf(breadcrumb + used,
                                     sizeof(breadcrumb) - used,
                                     "%s%08x", i ? "," : "", words[i]);
                    if (n < 0 || (size_t)n >= sizeof(breadcrumb) - used)
                        break;
                    used += (size_t)n;
                }
                const uint32_t *jit = (const uint32_t *)(const void *)code;
                uint64_t slot = 0;
                int slot_valid = 1;
                for (unsigned i = 3; i <= 5; i++) {
                    uint32_t insn = jit[i];
                    uint32_t opcode = insn & 0x7f800000u;
                    uint32_t expected = i == 3 ? 0x52800000u : 0x72800000u;
                    if (opcode != expected || (insn & 31u) != 18u) {
                        slot_valid = 0;
                        break;
                    }
                    unsigned shift = ((insn >> 21) & 3u) * 16u;
                    uint64_t mask = UINT64_C(0xffff) << shift;
                    slot = (slot & ~mask) |
                           ((uint64_t)((insn >> 5) & 0xffffu) << shift);
                }
                if (slot_valid && slot >= UINT64_C(0xffff000040000000) &&
                    slot < UINT64_C(0xffff000080000000)) {
                    uint64_t *task_reg;
                    CHashGlblVar *fs_global = (CHashGlblVar *)HashFind(
                        "Fs", Fs->hash_table, HTT_GLBL_VAR, 1);
                    const char *slot_symbol = "<unmatched>";
                    const char *slot_kind = "unknown";
                    for (CHashTable *table = Fs->hash_table; table;
                         table = table->next) {
                        if (!table->body || table->mask < 0 ||
                            table->mask > (1 << 20))
                            continue;
                        for (int64_t bucket = 0; bucket <= table->mask; bucket++) {
                            for (CHash *entry = table->body[bucket]; entry;
                                 entry = entry->next) {
                                if ((entry->type & HTT_GLBL_VAR) &&
                                    &((CHashGlblVar *)entry)->data_addr ==
                                        (void *)(uintptr_t)slot) {
                                    slot_symbol = entry->str;
                                    slot_kind = "global-data-slot";
                                    goto found_slot_symbol;
                                }
                                if ((entry->type & HTT_FUN) &&
                                    &((CHashFun *)entry)->fun_ptr ==
                                        (void *)(uintptr_t)slot) {
                                    slot_symbol = entry->str;
                                    slot_kind = "function-pointer";
                                    goto found_slot_symbol;
                                }
                            }
                        }
                    }
found_slot_symbol:
                    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(task_reg));
                    int n = snprintf(
                        breadcrumb + used, sizeof(breadcrumb) - used,
                        " slot=%p slot_symbol=%s slot_kind=%s slot_value=%p c_Fs=%p c_Fs_value=%p task_reg=%p Fs_global=%p Fs_data=%p",
                        (void *)(uintptr_t)slot,
                        slot_symbol,
                        slot_kind,
                        (void *)(uintptr_t)*(volatile uint64_t *)(uintptr_t)slot,
                        (void *)&Fs, (void *)Fs, (void *)task_reg,
                        (void *)fs_global,
                        fs_global ? fs_global->data_addr : NULL);
                    if (n > 0 && (size_t)n < sizeof(breadcrumb) - used)
                        used += (size_t)n;
                }
                if (used + 2 < sizeof(breadcrumb)) {
                    breadcrumb[used++] = '\n';
                    breadcrumb[used] = '\0';
                }
                zc_output(breadcrumb);
            }
            if (stock_startos_probe_trace && has_statement &&
                stock_startos_probe_trace_count < 512) {
                char breadcrumb[320];
                snprintf(breadcrumb, sizeof(breadcrumb),
                         "stock-startos: execute %s:%lld token=%lld name=%s\n",
                         statement_file && statement_file->filename ?
                             statement_file->filename : "<unknown>",
                         (long long)statement_line, (long long)lex->cur_tok,
                         lex->string);
                zc_output(breadcrumb);
                stock_startos_probe_trace_count++;
            }
            if (lex->port_sync)
                lex->port_sync(lex);
            uint64_t start = record_answer ? counter_now() : 0;
            int source_job = guest_task_bound &&
                             guest_fibers[guest_current].source_job_active;
            if (source_job)
                guest_task_exe_active = 0;
            /* Aiwnios may attach initialization work to an IC_NOP
             * declaration, so still execute it. Its otherwise empty RET and
             * an #include's optional semicolon have no new expression value. */
            if (!just_load) {
                int64_t value = FFI_CALL_TOS_0(code);
                if (!return_expr || has_statement)
                    result = value;
            }
            if (source_job)
                guest_task_exe_active = 1;
            uint64_t end = record_answer ? counter_now() : 0;
            free(code);
            execution.code = NULL;
            if (!just_load && has_statement && record_answer && guest_task_bound) {
                unsigned char *words = (unsigned char *)guest_fibers[guest_current].words;
                uint64_t frequency;
                __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
                double elapsed = frequency ? (double)(end - start) / (double)frequency : 0.0;
                *(int64_t *)(words + guest_answer_off) = result;
                words[guest_answer_type_off] = zeal_answer_type(raw_type);
                memcpy(words + guest_answer_time_off, &elapsed, sizeof(elapsed));
                words[guest_new_answer_off] = 1;
            }
        }
        CodeCtrlPop(cc);
        CodeCtrlPush(cc);
    }
    source_execution_leave(&execution);
    return just_load ? 1 : result;
}
#include "user_compiler.h"

static int64_t execute_source_result(const char *path, const char *src,
                                     int return_expr, int record_answer) {
    return execute_source_mode(path, src, return_expr, record_answer, NULL, 0, 0, 1, NULL);
}
struct source_call_scope {
    struct guest_unwind unwind;
    int previous_compiling, previous_jobs;
};
static void source_call_cleanup(struct guest_unwind *scope) {
    struct source_call_scope *call = (struct source_call_scope *)scope;
    guest_task_exe_active = call->previous_compiling;
    guest_fibers[guest_current].source_job_active = call->previous_jobs;
}
static int64_t host_exe_puts_mode(int64_t *a, int throwing) {
    const char *source = (const char *)(uintptr_t)a[0];
    const char *filename = (const char *)(uintptr_t)a[1];
    char path[134];
    /* CMain's ExeFile wrapper supplies a short #include string. File contents
     * are read by the lexer and retain their actual include directories. The
     * wrapper's filename is a diagnostic label; its initial include resolves
     * from the calling task's directory, rather than that label's parent. */
    const int64_t supported = 0x001 | 0x008 | 0x040;
    if (!guest_task_bound || !source)
        zc_fail("ExePutS requires source and a guest task");
    if (a[2] & ~supported)
        zc_fail("ExePutS compiler flags are not supported by the ARM64 bootstrap");
    if (a[3])
        zc_fail("ExePutS hash-table contexts are not supported by the ARM64 bootstrap");
    if (guest_task_exe_active)
        zc_fail("ExePutS during compilation is unsupported");
    size_t length = 0;
    while (length <= 4096 && source[length])
        length++;
    if (length > 4096)
        zc_fail("ExePutS text exceeds 4096 bytes; use ExeFile for source files");
    if (filename && guest_path(filename, path))
        zc_fail("ExePutS filename is invalid");
    struct guest_fiber *f = &guest_fibers[guest_current];
    struct source_call_scope call = {
        .previous_compiling = guest_task_exe_active,
        .previous_jobs = f->source_job_active
    };
    guest_unwind_enter(&call.unwind, source_call_cleanup, NULL);
    f->source_job_active++;
    guest_task_exe_active = 1;
    int64_t result = execute_source_mode(filename ? path : throwing ? "<ExePutS2>" : "<ExePutS>",
        source, 1, 1, guest_current_dir(), a[2], !!(a[2] & 0x040), throwing ? 2 : 1, NULL);
    guest_unwind_leave(&call.unwind);
    return result;
}
static int64_t host_exe_puts(int64_t *a) {
    return host_exe_puts_mode(a, 0);
}
static int64_t host_exe_puts2(int64_t *a) {
    int64_t args[4] = {a[0], a[1], a[2], 0};
    return host_exe_puts_mode(args, 1);
}
static size_t format_text(char *output, size_t capacity, const char *format,
                          int64_t argc, const int64_t *argv, int strip_markers);
static size_t format_f64_exponent(char *output, size_t capacity,
                                  uint64_t bits, int precision, int uppercase) {
    size_t used = 0;
#define EXP_BYTE(ch) do { \
    if (used == capacity - 1) zc_fail("formatted exponent exceeds buffer"); \
    output[used++] = (char)(ch); \
} while (0)
    unsigned exponent_bits = (unsigned)((bits >> 52) & 0x7ffu);
    uint64_t fraction = bits & 0x000fffffffffffffULL;
    int negative = (int)(bits >> 63);
    if (exponent_bits == 0x7ffu) {
        if (negative) EXP_BYTE('-');
        const char *special = fraction ? (uppercase ? "NAN" : "nan")
                                       : (uppercase ? "INF" : "inf");
        while (*special) EXP_BYTE(*special++);
        output[used] = 0;
        return used;
    }

    if (precision < 0) precision = 0;
    if (precision > 6) precision = 6;
    double value;
    memcpy(&value, &bits, sizeof(value));
    if (negative) value = -value;
    int exponent = 0;
    if (value != 0.0) {
        while (value >= 10.0) { value *= 0.1; exponent++; }
        while (value < 1.0) { value *= 10.0; exponent--; }
    }
    double mantissa = value;
    uint64_t mantissa_bits;
    memcpy(&mantissa_bits, &mantissa, sizeof(mantissa_bits));
    char formatted[32];
    char *end = formatted;
    hc_fmt_f64_bits(&end, mantissa_bits, precision);
    *end = 0;
    if (formatted[0] == '1' && formatted[1] == '0' &&
        (formatted[2] == '.' || formatted[2] == 0)) {
        exponent++;
        mantissa = 1.0;
        memcpy(&mantissa_bits, &mantissa, sizeof(mantissa_bits));
        end = formatted;
        hc_fmt_f64_bits(&end, mantissa_bits, precision);
        *end = 0;
    }
    if (negative) EXP_BYTE('-');
    for (const char *p = formatted; *p; p++) EXP_BYTE(*p);
    EXP_BYTE(uppercase ? 'E' : 'e');
    EXP_BYTE(exponent < 0 ? '-' : '+');
    unsigned magnitude = exponent < 0 ? (unsigned)-exponent : (unsigned)exponent;
    char digits[8];
    unsigned count = 0;
    do { digits[count++] = (char)('0' + magnitude % 10); magnitude /= 10; }
    while (magnitude && count < sizeof(digits));
    while (count < 2) digits[count++] = '0';
    while (count) EXP_BYTE(digits[--count]);
    output[used] = 0;
#undef EXP_BYTE
    return used;
}
static int64_t host_sys(int64_t *a) {
    if (!guest_task_bound ||
        (guest_task_exe_active && guest_current != GUEST_SYSTEM) ||
        (guest_current == GUEST_EXECUTIVE && guest_job_call_active))
        zc_fail("Sys requires a cooperative execution context");
    char source[4097];
    format_text(source, sizeof(source), (const char *)(uintptr_t)a[0],
                a[1], (const int64_t *)(uintptr_t)a[2], 0);
    struct guest_fiber *server = guest_fibers[GUEST_SYSTEM].state == GUEST_RUNNABLE
        ? &guest_fibers[GUEST_SYSTEM] : &guest_fibers[0];
    int self = server == &guest_fibers[guest_current];
    int64_t request[4] = {
        (int64_t)(uintptr_t)server->words,
        (int64_t)(uintptr_t)guest_fibers[guest_current].words,
        (int64_t)(uintptr_t)source,
        self ? 0 : GUEST_JOBF_WAKE_MASTER
    };
    int64_t job = host_task_exe_mode(request, 1);
    if (!job)
        return 0;
    if (self) {
        int64_t handle[2] = {0, 0};
        (void)host_jobs_handler_mode(handle, 1);
    }
    int64_t result = 0, scan[2] = {job, (int64_t)(uintptr_t)&result};
    if (!host_job_res_scan(scan))
        zc_fail("system request did not complete");
    return result;
}
static int64_t host_exe_print_mode(int64_t *a, int throwing) {
    char source[4097];
    format_text(source, sizeof(source), (const char *)(uintptr_t)a[0],
                a[1], (const int64_t *)(uintptr_t)a[2], 0);
    int64_t args[4] = {(int64_t)(uintptr_t)source, 0, 0, 0};
    return host_exe_puts_mode(args, throwing);
}
static int64_t host_exe_print(int64_t *a) {
    return host_exe_print_mode(a, 0);
}
static int64_t host_exe_print2(int64_t *a) {
    return host_exe_print_mode(a, 1);
}
static int64_t host_print(int64_t *a);
/* Bounded formatter shared by Print, source generation and StrPrintJoin.
 * Formatting preserves DolDoc markers, including adjacent end/start dollars.
 * Their interpretation belongs to the document consumer. Empty generated
 * string statements remain valid source. */
static size_t format_text(char *output, size_t capacity, const char *format,
                          int64_t argc, const int64_t *argv, int strip_markers) {
    size_t used = 0;
    int64_t arg = 0;
    if (!format || argc < 0 || argc > 64 || (argc && !argv))
        zc_fail("format arguments are invalid");
#define FMT_BYTE(ch) do { \
    if (used == capacity - 1) zc_fail("formatted text exceeds buffer"); \
    output[used++] = (char)(ch); \
} while (0)
    for (size_t i = 0;;) {
        if (!format[i]) break;
        if (strip_markers && format[i] == '$' && format[i + 1] == '$') {
            /* Text console has no DolDoc style state; drop $$...$$ markers. */
            i += 2;
            while (format[i] && !(format[i] == '$' && format[i + 1] == '$'))
                i++;
            if (format[i] == '$' && format[i + 1] == '$')
                i += 2;
            continue;
        }
        /* Aiwnios string decoding can normalize doubled DolDoc delimiters
         * from source text to single-dollar tags before calling Print. */
        if (strip_markers && (!strncmp(format + i, "$PT$", 4) ||
            !strncmp(format + i, "$FG$", 4))) {
            i += 4;
            continue;
        }
        if (format[i] != '%') {
            FMT_BYTE(format[i++]);
            continue;
        }
        if (!format[i + 1])
            zc_fail("format ends with percent");
        size_t spec = i + 1;
        int precision = 1;
        int has_precision = 0;
        int left = 0, zero_pad = 0, group_commas = 0;
        int truncate = 0, escape_dollars = 0;
        int engineering = 0, engineering_auto = 0, engineering_exp = 0;
        size_t width = 0;
        /* ZealOS character-repeat formats use either a literal count
         * (%h7c) or a secondary count argument (%h*c). Repeat the whole
         * packed character value, not just its low byte. Check the total
         * before looping so zero/huge counts remain bounded. */
        if (format[spec] == 'h' &&
            (format[spec + 1] == '*' ||
             (format[spec + 1] >= '0' && format[spec + 1] <= '9'))) {
            size_t repeat_spec = spec + 1;
            int64_t count = 0;
            int dynamic_count = 0;
            if (format[repeat_spec] == '*') {
                dynamic_count = 1;
                repeat_spec++;
            } else {
                while (format[repeat_spec] >= '0' && format[repeat_spec] <= '9') {
                    if (count < (int64_t)capacity)
                        count = count * 10 + format[repeat_spec] - '0';
                    repeat_spec++;
                }
            }
            if (format[repeat_spec] == 'c' || format[repeat_spec] == 'C') {
                if (dynamic_count) {
                    if (arg >= argc) zc_fail("format needs repeat argument");
                    count = argv[arg++];
                }
                if (arg >= argc) zc_fail("format needs character argument");
                uint64_t packed = (uint64_t)argv[arg++];
                unsigned length = 0;
                while (length < 8 && (unsigned char)(packed >> (length * 8))) length++;
                if (count > 0 && length) {
                    if ((uint64_t)count > (capacity - 1 - used) / length)
                        zc_fail("formatted text exceeds buffer");
                    for (int64_t repeat = 0; repeat < count; repeat++)
                        for (unsigned byte = 0; byte < length; byte++)
                            FMT_BYTE(packed >> (byte * 8));
                }
                i = repeat_spec + 1;
                continue;
            }
        }
        while (format[spec] == '-' || format[spec] == '0' || format[spec] == ',') {
            if (format[spec] == '-') left = 1;
            else if (format[spec] == '0') zero_pad = 1;
            else group_commas = 1;
            spec++;
        }
        /* String width/truncation is needed by the original border callbacks.
         * Numeric width remains outside this formatter's current subset. */
        if (format[spec] == '*') {
            if (arg >= argc) zc_fail("format needs a width argument");
            int64_t requested = argv[arg++];
            if (requested < 0) {
                left = 1;
                width = (uint64_t)(-(requested + 1)) + 1;
            } else width = (uint64_t)requested;
            spec++;
        } else while (format[spec] >= '0' && format[spec] <= '9') {
            if (width < capacity) width = width * 10 + (format[spec] - '0');
            spec++;
        }
        if (width >= capacity) zc_fail("format width exceeds buffer");
        if (format[spec] == '.') {
            has_precision = 1;
            precision = 0;
            spec++;
            while (format[spec] >= '0' && format[spec] <= '9') {
                if (precision < 100)
                    precision = precision * 10 + (format[spec] - '0');
                spec++;
            }
        }
        /* The upstream formatter accepts grouping after precision too, as in
         * %12.2,f. Keep the pre-width flag accepted by the existing subset. */
        for (;;) {
            if (format[spec] == ',') { group_commas = 1; spec++; }
            else if (format[spec] == 't') { truncate = 1; spec++; }
            else if (format[spec] == 'h') {
                engineering = 1;
                spec++;
                if (format[spec] == '?') {
                    engineering_auto = 1;
                    spec++;
                } else {
                    int negative = 0;
                    if (format[spec] == '*') {
                        if (arg >= argc) zc_fail("format needs engineering exponent");
                        engineering_exp = (int)argv[arg++];
                        spec++;
                    } else {
                        if (format[spec] == '-') { negative = 1; spec++; }
                        while (format[spec] >= '0' && format[spec] <= '9') {
                            if (engineering_exp < 1000)
                                engineering_exp = engineering_exp * 10 + format[spec] - '0';
                            spec++;
                        }
                        if (negative) engineering_exp = -engineering_exp;
                    }
                }
            } else break;
        }
        /* Aiwnios can normalize %$$Q to %$Q while decoding source strings. */
        if (format[spec] == '$') {
            size_t escaped = spec + 1;
            if (format[escaped] == '$') escaped++;
            if (format[escaped] == 'Q') { spec = escaped; escape_dollars = 1; }
        }
        char code = format[spec];
        if (!code)
            zc_fail("format ends with incomplete conversion");
        i = spec + 1;
        if (code == '%') {
            FMT_BYTE('%');
            continue;
        }
        if (code != 'c' && code != 'C' && code != 's' && code != 'Q' &&
            code != 'q' &&
            code != 'S' && code != 'z' && code != 'Z' && code != 'o' && code != 'D' && code != 'T' &&
            code != 'd' && code != 'u' && code != 'x' && code != 'X' &&
            code != 'b' && code != 'B' &&
            code != 'e' && code != 'E' &&
            code != 'f' && code != 'F' && code != 'g' && code != 'G' &&
            code != 'n' && code != 'p' && code != 'P')
        {
            printf("zc: unsupported format conversion '%c' in %s\n", code, format);
            zc_fail("format code is unsupported");
        }
        if (arg >= argc)
            zc_fail("format needs another argument");
        if (code == 'P') {
            uint64_t pointer = (uint64_t)argv[arg++];
            char pointer_link[128];
            int length = snprintf(pointer_link, sizeof(pointer_link),
                "$$LK,\"0x%016llX\",A=\"AD:0x%016llX\"$$",
                (unsigned long long)pointer, (unsigned long long)pointer);
            if (length < 0 || (size_t)length >= sizeof(pointer_link) ||
                (size_t)length > capacity - 1 - used)
                zc_fail("formatted pointer link exceeds buffer");
            for (int j = 0; j < length; j++) FMT_BYTE(pointer_link[j]);
            continue;
        }
        if (code == 'c' || code == 'C') {
            /* ZealOS %c/%C print the nonzero bytes of a packed I64 value. */
            uint64_t packed = (uint64_t)argv[arg++];
            for (unsigned byte = 0; byte < 8; byte++) {
                unsigned char ch = (unsigned char)(packed >> (byte * 8));
                if (!ch) break;
                if (code == 'C' && ch >= 'a' && ch <= 'z')
                    ch -= 'a' - 'A';
                FMT_BYTE(ch);
            }
        } else if (code == 's' || code == 'q' || code == 'Q' || code == 'o' ||
                   code == 'S' || code == 'z' || code == 'Z' || code == 'D' || code == 'T') {
            size_t field_start = used;
            const char *s;
            char *owned = NULL;
            if (code == 'D' || code == 'T') {
                const char *name = code == 'D' ? "MPrintDate" : "MPrintTime";
                CHashFun *sub = (CHashFun *)HashFind(name, Fs->hash_table, HTT_FUN, 1);
                if (!sub || !sub->fun_ptr || sub->argc != 1 || (sub->base.base.type & HTF_EXTERN))
                    zc_fail("date format conversion requires its source helper");
                owned = (char *)(uintptr_t)FFI_CALL_TOS_1(sub->fun_ptr, argv[arg++]);
                s = owned;
            } else if (code == 'o') {
                s = argv[arg++] ? "TRUE" : "FALSE";
            } else if (code == 'z' || code == 'Z') {
                if (arg + 2 > argc) zc_fail("format needs index and list arguments");
                const char *name = code == 'z' ? "ListSub" : "DefineSub";
                CHashFun *sub = (CHashFun *)HashFind(name, Fs->hash_table, HTT_FUN, 1);
                if (!sub || !sub->fun_ptr || sub->argc != 2 || (sub->base.base.type & HTF_EXTERN))
                    zc_fail("format list conversion requires its source helper");
                s = (const char *)(uintptr_t)FFI_CALL_TOS_2(sub->fun_ptr, argv[arg], argv[arg + 1]);
                arg += 2;
                if (!s) s = "";
            } else if (code == 'S') {
                CHashFun *define = (CHashFun *)HashFind("Define", Fs->hash_table, HTT_FUN, 1);
                if (!define || !define->fun_ptr || define->argc != 1 ||
                    (define->base.base.type & HTF_EXTERN))
                    zc_fail("format %S requires Define");
                s = (const char *)(uintptr_t)FFI_CALL_TOS_1(define->fun_ptr, argv[arg]);
                arg++;
                if (!s) s = "";
            } else s = (const char *)(uintptr_t)argv[arg++];
            /* ZealOS forms use NULL string fields to represent an empty
             * value (for example Form.ZC's optional second address). */
            if (!s && code == 's') s = "";
            if (!s) zc_fail("format %s argument is null");
            for (size_t j = 0; s[j]; j++) {
                if (truncate && width && used - field_start >= width) break;
                if (code == 'q') {
                    /* Decode the string escapes accepted by ZealOS MPrintq.
                     * Embedded NUL naturally terminates the resulting C string. */
                    unsigned char ch = (unsigned char)s[j];
                    if (ch == '\\' && s[j + 1]) {
                        unsigned char next = (unsigned char)s[j + 1];
                        switch (next) {
                        case '0':
                            j++;
                            goto decoded_string_end;
                        case '\'': ch = '\''; j++; break;
                        case '`': ch = '`'; j++; break;
                        case '"': ch = '"'; j++; break;
                        case '\\': ch = '\\'; j++; break;
                        case 'd': ch = '$'; j++; break;
                        case 'n': ch = '\n'; j++; break;
                        case 'r': ch = '\r'; j++; break;
                        case 't': ch = '\t'; j++; break;
                        case 'x': case 'X': {
                            unsigned value = 0, digits = 0;
                            j++;
                            while (digits < 2 && s[j + 1]) {
                                unsigned char hex = (unsigned char)s[j + 1];
                                unsigned nibble;
                                if (hex >= '0' && hex <= '9') nibble = hex - '0';
                                else if (hex >= 'a' && hex <= 'f') nibble = hex - 'a' + 10;
                                else if (hex >= 'A' && hex <= 'F') nibble = hex - 'A' + 10;
                                else break;
                                value = (value << 4) | nibble;
                                digits++;
                                j++;
                            }
                            ch = (unsigned char)value;
                            break;
                        }
                        default:
                            /* Unknown escapes preserve the slash, matching
                             * the source routine's two-byte walk. */
                            break;
                        }
                    } else if (ch == '$' && s[j + 1] == '$') {
                        j++;
                    }
                    if (!ch)
                        goto decoded_string_end;
                    FMT_BYTE(ch);
                } else if (code == 'Q') {
                    switch (s[j]) {
                    case '"': FMT_BYTE('\\'); FMT_BYTE('"'); break;
                    case '\\': FMT_BYTE('\\'); FMT_BYTE('\\'); break;
                    case '\n': FMT_BYTE('\\'); FMT_BYTE('n'); break;
                    case '\r': FMT_BYTE('\\'); FMT_BYTE('r'); break;
                    case '\t': FMT_BYTE('\\'); FMT_BYTE('t'); break;
                    case '$':
                        if (escape_dollars) { FMT_BYTE('\\'); FMT_BYTE('x'); FMT_BYTE('2'); FMT_BYTE('4'); }
                        else { FMT_BYTE('$'); FMT_BYTE('$'); }
                        break;
                    default: FMT_BYTE(s[j]); break;
                    }
                } else
                    FMT_BYTE(s[j]);
            }
decoded_string_end: ;
            free(owned);
            size_t length = used - field_start;
            if (truncate && width && length > width) used = field_start + (length = width);
            if (width > length) {
                size_t pad = width - length;
                if (pad > capacity - 1 - used) zc_fail("formatted text exceeds buffer");
                if (!left) {
                    memmove(output + field_start + pad, output + field_start, length);
                    memset(output + field_start, ' ', pad);
                    used += pad;
                } else while (pad--) FMT_BYTE(' ');
            }
        } else {
            char number[128];
            size_t length = 0;
            if (engineering && (code == 'd' || code == 'u' || code == 'n' ||
                                code == 'f' || code == 'F' || code == 'g' || code == 'G')) {
                double value;
                if (code == 'n' || code == 'f' || code == 'F' || code == 'g' || code == 'G') {
                    uint64_t bits = (uint64_t)argv[arg++];
                    memcpy(&value, &bits, sizeof(value));
                } else {
                    value = code == 'd' ? (double)argv[arg++] : (double)(uint64_t)argv[arg++];
                }
                int negative = value < 0.0;
                double scaled = negative ? -value : value;
                int exponent = 0;
                static const char *const si_suffix[] = {
                    "y", "z", "a", "f", "p", "n", "µ", "m", " ",
                    "K", "M", "G", "T", "P", "E", "Z", "Y"
                };
                if (engineering_auto) {
                    while (scaled >= 1000.0 && exponent < 24) {
                        scaled /= 1000.0;
                        exponent += 3;
                    }
                    while (scaled > 0.0 && scaled < 1.0 && exponent > -24) {
                        scaled *= 1000.0;
                        exponent -= 3;
                    }
                } else if (engineering_exp > 0) {
                    for (int e = 0; e < engineering_exp && e < 300; e++) scaled /= 10.0;
                    exponent = engineering_exp;
                } else if (engineering_exp < 0) {
                    for (int e = 0; e > engineering_exp && e > -300; e--) scaled *= 10.0;
                    exponent = engineering_exp;
                }
                int suffix_index = exponent / 3 + 8;
                const char *suffix = suffix_index >= 0 && suffix_index < 17
                    ? si_suffix[suffix_index] : "";
                int digits = has_precision ? precision : (code == 'd' || code == 'u' ? 3 : 5);
                if (digits < 0) digits = 0;
                if (digits > 9) digits = 9;
                char *end = number;
                if (negative) *end++ = '-';
                uint64_t scaled_bits;
                memcpy(&scaled_bits, &scaled, sizeof(scaled_bits));
                hc_fmt_f64_bits(&end, scaled_bits, digits);
                *end = 0;
                length = (size_t)(end - number);
                while (!has_precision && length && number[length - 1] == '0' &&
                       memchr(number, '.', length)) number[--length] = 0;
                if (!has_precision && length && number[length - 1] == '.') number[--length] = 0;
                size_t suffix_length = strlen(suffix);
                if (suffix_length > sizeof(number) - length - 1) zc_fail("format suffix exceeds buffer");
                memcpy(number + length, suffix, suffix_length);
                length += suffix_length;
                number[length] = 0;
            } else if (code == 'n') {
                char *end = number;
                hc_fmt_f64_bits(&end, (uint64_t)argv[arg++], has_precision ? precision : 5);
                *end = 0;
                length = (size_t)(end - number);
            } else if (code == 'f' || code == 'F') {
                char *end = number;
                hc_fmt_f64_bits(&end, (uint64_t)argv[arg++],
                                has_precision ? precision : 1);
                *end = 0;
                length = (size_t)(end - number);
            } else if (code == 'g' || code == 'G') {
                uint64_t bits = (uint64_t)argv[arg++];
                char *end = number;
                int significant = has_precision ? precision : 6;
                if (significant < 1) significant = 1;
                hc_fmt_f64_g_bits(&end, bits, significant, code == 'G');
                *end = 0;
                length = (size_t)(end - number);
            } else if (code == 'e' || code == 'E') {
                uint64_t bits = (uint64_t)argv[arg++];
                int decimals = has_precision ? precision : 6;
                length = format_f64_exponent(number, sizeof(number), bits,
                                             decimals, code == 'E');
            } else if (code == 'p') {
                uintptr_t address = (uintptr_t)argv[arg++];
                uintptr_t offset = 0;
                const char *symbol = zc_debug_function_for_pc(address, &offset);
                if (symbol) {
                    /* The diagnostic lookup finds the nearest preceding name.
                     * Only use it for addresses within the same live allocation. */
                    uintptr_t entry = address - offset;
                    struct block *block;
                    for (block = arenas[1]; block; block = block->next) {
                        uintptr_t start = (uintptr_t)(block + 1);
                        if (block->used && entry >= start && address - start < block->requested)
                            break;
                    }
                    if (!block)
                        symbol = NULL;
                }
                if (symbol) {
                    size_t name_length = strlen(symbol);
                    if (name_length > 96)
                        name_length = 96;
                    number[0] = '&';
                    memcpy(number + 1, symbol, name_length);
                    number[name_length + 1] = 0;
                    if (!group_commas)
                        snprintf(number + name_length + 1,
                                 sizeof(number) - name_length - 1, "+0x%04lX",
                                 (unsigned long)offset);
                } else if (group_commas)
                    snprintf(number, sizeof(number), ".");
                else
                    snprintf(number, sizeof(number), "%lX", (unsigned long)address);
                length = strlen(number);
            } else if (code == 'x' || code == 'X' || code == 'u' ||
                       code == 'b' || code == 'B') {
                static const char lower_digits[] = "0123456789abcdef";
                static const char upper_digits[] = "0123456789ABCDEF";
                const char *digits = code == 'X' ? upper_digits : lower_digits;
                uint64_t value = (uint64_t)argv[arg++];
                char reversed[64];
                unsigned base = code == 'b' || code == 'B' ? 2 :
                                code == 'u' ? 10 : 16;
                size_t n = 0;
                do {
                    unsigned digit = (unsigned)(value % base);
                    reversed[n++] = base == 10 ? (char)('0' + digit) : digits[digit];
                    value /= base;
                } while (value && n < sizeof(reversed));
                while (n)
                    number[length++] = reversed[--n];
                number[length] = 0;
            } else {
                int64_t value = argv[arg++];
                char digits[32];
                size_t n = 0;
                uint64_t mag;
                if (value < 0) {
                    number[length++] = '-';
                    mag = (uint64_t)(-(value + 1)) + 1;
                } else
                    mag = (uint64_t)value;
                do {
                    digits[n++] = (char)('0' + (mag % 10));
                    mag /= 10;
                } while (mag && n < sizeof(digits));
                while (n)
                    number[length++] = digits[--n];
                number[length] = 0;
            }
            if (group_commas && (code == 'd' || code == 'u' ||
                                 code == 'f' || code == 'F' ||
                                 code == 'g' || code == 'G')) {
                size_t first_digit = number[0] == '-' || number[0] == '+' ? 1 : 0;
                size_t integer_end = length;
                if (code == 'f' || code == 'F' || code == 'g' || code == 'G') {
                    for (size_t j = first_digit; j < length; j++)
                        if (number[j] == '.' || number[j] == 'e' || number[j] == 'E') {
                            integer_end = j;
                            break;
                        }
                }
                size_t digit_count = integer_end - first_digit;
                size_t commas = digit_count ? (digit_count - 1) / 3 : 0;
                int all_digits = digit_count > 0;
                for (size_t j = first_digit; j < integer_end; j++)
                    if (number[j] < '0' || number[j] > '9') all_digits = 0;
                if (commas && all_digits) {
                    char grouped[128];
                    size_t grouped_length = 0;
                    if (first_digit)
                        grouped[grouped_length++] = number[0];
                    for (size_t j = 0; j < digit_count; j++) {
                        if (j && (digit_count - j) % 3 == 0)
                            grouped[grouped_length++] = ',';
                        grouped[grouped_length++] = number[first_digit + j];
                    }
                    memcpy(grouped + grouped_length, number + integer_end,
                           length - integer_end);
                    grouped_length += length - integer_end;
                    memcpy(number, grouped, grouped_length);
                    length = grouped_length;
                    number[length] = 0;
                }
            }
            size_t pad = width > length ? width - length : 0;
            if (length > capacity - 1 - used ||
                pad > capacity - 1 - used - length)
                zc_fail("formatted text exceeds buffer");
            if (pad && !left) {
                if (zero_pad && (number[0] == '-' || number[0] == '+')) {
                    FMT_BYTE(number[0]);
                    for (size_t j = 0; j < pad; j++) FMT_BYTE('0');
                    for (size_t j = 1; j < length; j++) FMT_BYTE(number[j]);
                } else {
                    char fill = zero_pad ? '0' : ' ';
                    for (size_t j = 0; j < pad; j++) FMT_BYTE(fill);
                    for (size_t j = 0; j < length; j++) FMT_BYTE(number[j]);
                }
            } else {
                for (size_t j = 0; j < length; j++) FMT_BYTE(number[j]);
                for (size_t j = 0; j < pad; j++) FMT_BYTE(' ');
            }
        }
    }
#undef FMT_BYTE
    output[used] = 0;
    return used;
}
static int64_t host_str_print_join(int64_t *a) {
    char *dst = (char *)(uintptr_t)a[0];
    const char *format = (const char *)(uintptr_t)a[1];
    int64_t argc = a[2];
    const int64_t *argv = (const int64_t *)(uintptr_t)a[3];
    char stack[4097];
    /* The end of one command followed by the start of another is "$$" in
     * decoded strings. Stripping it as a style tag truncated popup buttons
     * and subsequent fields. StrPrintJoin must preserve the full text. */
    size_t used = format_text(stack, sizeof(stack), format, argc, argv, 0);
    if (!dst) {
        CHeapCtrl *owner = guest_task_bound ? &guest_fibers[guest_current].heap_owner
                                            : &data_heap;
        dst = __AIWNIOS_MAlloc((int64_t)used + 1, owner);
        if (!dst)
            zc_fail("StrPrintJoin allocation failed");
    }
    memcpy(dst, stack, used + 1);
    return (int64_t)(uintptr_t)dst;
}
static int64_t host_stream_print(int64_t *a) {
    CLexer *lex = NULL;
    if (guest_task_bound) {
        /* A different task can compile while this one is yielded. Find the
         * current task's innermost source, not the process-global last lexer. */
        for (struct guest_unwind *scope = guest_fibers[guest_current].unwind;
             scope; scope = scope->previous) {
            if (scope->cleanup == source_execution_cleanup) {
                lex = ((struct source_execution *)scope)->lex;
                break;
            }
        }
    }
    if (!lex)
        lex = guest_active_compile_lex;
    if (!lex || !lex->port_exe_stream) {
        zc_output("Err: No exe{} block\n");
        return 0;
    }
    CExeStream *stream = lex->port_exe_stream;
    char output[4097];
    size_t n = format_text(output, sizeof(output),
                           (const char *)(uintptr_t)a[0], a[1],
                           (const int64_t *)(uintptr_t)a[2], 0);
    if (stream->length < 0 || (uint64_t)stream->length > INT64_MAX - n - 1)
        zc_fail("#exe stream size overflow");
    size_t old = (size_t)stream->length;
    char *next = __AIWNIOS_MAlloc((int64_t)(old + n + 1), lex->hc);
    if (!next)
        zc_fail("#exe stream allocation failed");
    if (old)
        memcpy(next, stream->text, old);
    memcpy(next + old, output, n + 1);
    __AIWNIOS_Free(stream->text);
    stream->text = next;
    stream->length = (int64_t)(old + n);
    return 0;
}
/* Stock Compiler/CMisc.ZC implements StreamDir by emitting DirFile() for the
 * active include. The ARM64 early compiler environment only declared the
 * symbol, leaving its startup pointer at DoNothing. Emit the active lexer's
 * source directory directly so stock __DIR__ macros work during boot too. */
static int64_t host_stream_dir(int64_t *a) {
    (void)a;
    if (stock_startos_probe_trace)
        zc_output("stock-startos: entered host StreamDir\n");
    CLexer *lex = NULL;
    if (guest_task_bound) {
        for (struct guest_unwind *scope = guest_fibers[guest_current].unwind;
             scope; scope = scope->previous) {
            if (scope->cleanup == source_execution_cleanup) {
                lex = ((struct source_execution *)scope)->lex;
                break;
            }
        }
    } else {
        lex = guest_active_compile_lex;
    }
    if (!lex || !lex->file || !lex->file->dir || !lex->port_exe_stream) {
        zc_output("Err: StreamDir requires an active source include\n");
        return 0;
    }
    int64_t values[1] = {(int64_t)(uintptr_t)lex->file->dir};
    int64_t call[3] = {(int64_t)(uintptr_t)"\"%s\"", 1,
                       (int64_t)(uintptr_t)values};
    return host_stream_print(call);
}
static int64_t host_print(int64_t *a) {
    const char *format = (const char *)(uintptr_t)a[0];
    int64_t argc = a[1];
    const int64_t *argv = (const int64_t *)(uintptr_t)a[2];
    char output[4097];
    format_text(output, sizeof(output), format, argc, argv, 0);
    zc_output(output);
    guest_task_text_output(output);
    return 0;
}
static int64_t host_print_err(int64_t *a) {
    zc_output("Err: ");
    return host_print(a);
}
static int64_t host_call(int64_t *a) {
    if (!a[0])
        return -1;
    void *code = (void *)(uintptr_t)a[0];
    uintptr_t address = (uintptr_t)code;
    /* ZealOS's Call executes code-heap allocations produced by runtime
     * compilers. On AArch64, stores through the data cache are not guaranteed
     * to become visible to instruction fetch until the range is synchronized.
     * Use the allocation's requested size so generated code can span any
     * number of cache lines without flushing the whole JIT arena. */
    if (address >= (uintptr_t)code_arena &&
        address < (uintptr_t)code_arena + CODE_BYTES) {
        int64_t size = host_managed_allocation_size(a);
        if (size > 0)
            __clear_cache(code, (unsigned char *)code + (size_t)size);
    }
    return FFI_CALL_TOS_0(code);
}
static int64_t call_ext_str(const char *name, int64_t argc, int64_t *argv) {
    CHashFun *fun;
    if (!name || !Fs || !Fs->hash_table || argc < 0 || argc > 64 ||
        (argc && !argv))
        return -1;
    fun = (CHashFun *)HashFind((char *)name, Fs->hash_table, HTT_FUN, 1);
    if (!fun || !fun->fun_ptr || (fun->base.base.type & HTF_EXTERN))
        return -1;
    return TempleOS_CallN(fun->fun_ptr, argc, argv);
}
static int64_t host_call_ext_str(int64_t *a) {
    return call_ext_str((const char *)(uintptr_t)a[0], a[1],
                        (int64_t *)(uintptr_t)a[2]);
}
/* ZcCallExtStr is a separate one-argument bridge used by TaskBridge. */
static int64_t host_call_ext_str_zero(int64_t *a) {
    return call_ext_str((const char *)(uintptr_t)a[0], 0, NULL);
}
static int64_t host_progress_reset(int64_t *a) {
    /* KMisc.ProgressBarsReset saves elapsed times before clearing the shared
     * records. The optional Win callback has no effect for a NULL path. */
    if (a[0]) {
        CHashFun *save = (CHashFun *)HashFind("ProgressBarsRegTf", Fs->hash_table, HTT_FUN, 1);
        if (save && save->fun_ptr && save->argc == 1 &&
            !(save->base.base.type & HTF_EXTERN))
            FFI_CALL_TOS_1(save->fun_ptr, a[0]);
    }
    memset(guest_progresses, 0, sizeof(guest_progresses));
    return 0;
}
static int execute_source(const char *path, const char *src) {
    (void)execute_source_mode(path, src, 0, 0, NULL, 0, 0, 0, NULL);
    return 0;
}
struct source_load_scope {
    struct guest_unwind unwind;
    char *source;
};
static void source_load_cleanup(struct guest_unwind *scope) {
    free(((struct source_load_scope *)scope)->source);
}
static int load_source_path(const char *path, int merged, int recover) {
    size_t n;
    char *src;
    if (!strncmp(path, "disk:", 5)) {
        src = disk_copy(path, &n, NULL);
    } else {
        char *owned = NULL;
        const unsigned char *s = merged ? source_file_find(path, &n, &owned)
                                        : source_find(path, &n);
        src = owned ? owned : s ? malloc(n + 1) : NULL;
        if (src && !owned) {
            memcpy(src, s, n);
            src[n] = 0;
        }
    }
    if (!src) {
        printf("zc: source not found: %s\n", path);
        return -1;
    }
    struct source_load_scope load = {.source = src};
    int registered = guest_task_bound;
    if (registered)
        guest_unwind_enter(&load.unwind, source_load_cleanup, NULL);
    if (!strcmp(path, "/System/Math/MathODE.ZC")) {
        execute_source("<X-Caliber frame trace bridge>",
            "extern U0 ZcXCaliberFrameTrace(I64 stage, CTask *task);");
        PrsBindCSymbol("ZcXCaliberFrameTrace", host_xcaliber_frame_trace, 2);
        execute_source("<X-Caliber input trace bridge>",
            "extern U0 ZcXCaliberInputTrace(CTask *task, F64 t_left, F64 t_right, I64 key_left, I64 key_right, I64 left_flags, I64 right_flags, I64 exploding, F64 ship_x, F64 ship_y);");
        PrsBindCSymbol("ZcXCaliberInputTrace", host_xcaliber_input_trace, 10);
        execute_source("<X-Caliber ODE trace bridge>",
            "extern U0 ZcXCaliberOdeTrace(CTask *task, F64 timeout_time, F64 t_desired, F64 ode_time, F64 fps, F64 frame_d);");
        PrsBindCSymbol("ZcXCaliberOdeTrace", host_xcaliber_ode_trace, 6);
        execute_source("<X-Caliber fire trace bridge>",
            "extern U0 ZcXCaliberFireTrace(I64 phase, I64 level, I64 shot_count, I64 x, I64 y);");
        PrsBindCSymbol("ZcXCaliberFireTrace", host_xcaliber_fire_trace, 5);
    }
    if (!strcmp(path, "/Kernel/Job.ZC")) {
        execute_source("<window focus trace bridge>",
            "extern U0 ZcFocusTrace(U8 *site, CTask *old_focus, "
            "CTask *new_focus);");
        PrsBindCSymbol("ZcFocusTrace", host_focus_trace, 3);
    }
    if (!strcmp(path, "/Kernel/Sched.ZC")) {
        execute_source("<scheduler focus trace bridge>",
            "extern U0 ZcFocusTrace(U8 *site, CTask *old_focus, "
            "CTask *new_focus);");
        PrsBindCSymbol("ZcFocusTrace", host_focus_trace, 3);
    }
    if (!strcmp(path, "/System/TaskBridge.ZC")) {
        execute_source("<stock StartOS source marker>",
                       "extern U0 ZcStockStartOSMark(I64 marker);");
        PrsBindCSymbol("ZcStockStartOSMark", host_stock_startos_mark, 1);
        /* DefineLoad can call this bridge while TaskBridge itself is being
         * compiled. Publish the extern and its implementation before parsing
         * the file; the later KernelB rebind remains useful for nested loads. */
        execute_source("<TaskBridge mirror define bridge>",
                       "extern U0 ZcDefineMirror(U8 *name, U8 *value);");
        PrsBindCSymbol("ZcDefineMirror", host_define_mirror, 2);
        /* Make the KernelC FIFO ABI available before MakeSystem compiles
         * CallerRep and GodExterns. The ordinary KernelC.HH hook runs in the
         * full module loader, after this direct stock-startup path needs it. */
        PrsBindCSymbol("FifoU8New", host_fifo_u8_new, 2);
        PrsBindCSymbol("FifoU8Del", host_fifo_u8_del, 1);
        PrsBindCSymbol("FifoU8Insert", host_fifo_u8_insert, 2);
        PrsBindCSymbol("FifoU8Remove", host_fifo_u8_remove, 2);
        PrsBindCSymbol("FifoU8Peek", host_fifo_u8_peek, 2);
        PrsBindCSymbol("FifoU8Flush", host_fifo_u8_flush, 1);
        PrsBindCSymbol("FifoU8Count", host_fifo_u8_count, 1);
        PrsBindCSymbol("FifoI64New", host_fifo_i64_new, 2);
        PrsBindCSymbol("FifoI64Del", host_fifo_i64_del, 1);
        PrsBindCSymbol("FifoI64Ins", host_fifo_i64_insert, 2);
        PrsBindCSymbol("FifoI64Remove", host_fifo_i64_remove, 2);
        PrsBindCSymbol("FifoI64Peek", host_fifo_i64_peek, 2);
        PrsBindCSymbol("FifoI64Flush", host_fifo_i64_flush_full, 1);
        PrsBindCSymbol("FifoI64Count", host_fifo_i64_count, 1);
        execute_source("<window focus trace bridge>",
            "extern U0 ZcFocusTrace(U8 *site, CTask *old_focus, "
            "CTask *new_focus);");
        PrsBindCSymbol("ZcFocusTrace", host_focus_trace, 3);
        execute_source("<pending break bridge>",
                       "extern U0 ZcGuestBreakUnlocked(CTask *task);");
        PrsBindCSymbol("ZcGuestBreakUnlocked", host_guest_break_unlocked, 1);
        PrsBindCSymbol("ZcSystemTask", host_system_task, 0);
        /* TaskBridge bodies call these services before the normal module
         * loader reaches its post-load bindings. Declare and bind the task
         * and screen adapters first so their compiled callsites are live. */
        execute_source("<early TaskBridge task and screen services>",
            "extern Bool TaskValidate(CTask *task);"
            "extern U0 TaskWait(CTask *task, Bool cmd_line_prompt);"
            "extern Bool ZcTaskWaitTimeout(CTask *task, I64 timeout_ms, "
            "Bool cmd_line_prompt);"
            "extern I64 ZcTabletSample();"
            "extern Bool ZcGrUpdateTaskWin(CTask *task);"
            "extern Bool ZcGrUpdateTaskODEs(CTask *task);"
            "extern Bool ZcODEsUpdate(CTask *task);"
            "extern U0 ZcGrUpdateTasks();"
            "extern U0 ZcGrScreenUpdate();"
            "extern U0 ZcGrScreenFullUpdate();"
            "extern I64 KbdMessagesQueue();"
            "extern CJob *TaskMessage(CTask *server, CTask *master, "
            "I64 message_code, I64 arg1, I64 arg2, I64 arg3);"
            "extern U8 *ZcLexDefineText(U8 *name);"
            "extern U0 ZcXCaliberFrameTrace(I64 stage, CTask *task);");
        PrsBindCSymbol("TaskValidate", host_task_validate, 1);
        PrsBindCSymbol("TaskWait", host_task_wait, 2);
        PrsBindCSymbol("ZcTaskWaitTimeout", host_task_wait_timeout, 3);
        PrsBindCSymbol("ZcTabletSample", host_zc_tablet_sample, 0);
        PrsBindCSymbol("ZcGrUpdateTaskWin", host_gr_update_task_win, 1);
        PrsBindCSymbol("ZcGrUpdateTaskODEs", host_gr_update_task_odes, 1);
        PrsBindCSymbol("ZcODEsUpdate", host_ode_update_task, 1);
        PrsBindCSymbol("ZcGrUpdateTasks", host_gr_update_tasks, 0);
        PrsBindCSymbol("ZcGrScreenUpdate", host_gr_screen_update, 0);
        PrsBindCSymbol("ZcGrScreenFullUpdate", host_gr_screen_full_update, 0);
        PrsBindCSymbol("KbdMessagesQueue", host_kbd_messages_queue, 0);
        PrsBindCSymbol("TaskMessage", host_task_message, 6);
        PrsBindCSymbol("ZcLexDefineText", host_lex_define_text, 1);
        PrsBindCSymbol("ZcXCaliberFrameTrace", host_xcaliber_frame_trace, 2);
        /* KDebug's CheckPtr is used by the stock ClassRep/DocForm sources.
         * The ARM64 hosted runtime validates live managed data/code blocks. */
        PrsBindCSymbol("CheckPtr", host_check_ptr, 1);
        /* KernelB-only callers need the text declaration before TaskBridge
         * is compiled. Re-declaring it inside the module creates a fresh,
         * unbound external slot before its function bodies are emitted. */
        if (!HashFind("text", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<TaskBridge text>", "extern CTextGlobals text;");
        guest_text_globals[4] = zeal_fb_screen_height() / 8;
        guest_text_globals[5] = zeal_fb_screen_width() / 8;
        PrsBindCSymbol("text", guest_text_globals, 0);
    }
    if (!strcmp(path, "/Kernel/SerialDev/Message.ZC")) {
        /* The guarded ARM64 Message.ZC overlay dispatches Ctrl-Alt callbacks
         * from decoded key messages. Declare and bind the bridge before the
         * source body is compiled, just as upstream binds its kernel hooks. */
        execute_source("<CtrlAlt dispatch bridge>",
            "extern Bool ZcCtrlAltDispatch(I64 message_code, I64 ch, "
            "I64 scan_code, CTask *task);");
        PrsBindCSymbol("ZcCtrlAltDispatch", host_ctrl_alt_dispatch, 4);
        execute_source("<X-Caliber input trace bridge>",
            "extern U0 ZcXCaliberMessageTrace(I64 message_code, I64 ch, "
            "I64 scan_code, CTask *task);");
        PrsBindCSymbol("ZcXCaliberMessageTrace", host_xcaliber_message_trace, 4);
        execute_source("<X-Caliber MessageScan trace bridge>",
            "extern U0 ZcXCaliberMessageScanTrace(CTask *task);");
        PrsBindCSymbol("ZcXCaliberMessageScanTrace",
                       host_xcaliber_message_scan_trace, 1);
    }
    int compile_error = 0;
    (void)execute_source_mode(path, src, 0, 0, NULL, 0, 0, recover, &compile_error);
    if (!strcmp(path, "/Compiler/CompilerB.HH"))
        guest_bind_stream_dir();
    if (compile_error) {
        if (registered) guest_unwind_leave(&load.unwind);
        else free(src);
        return -1;
    }
    if (!strcmp(path, "/Kernel/KernelA.HH")) {
        /* The x86 startup exports these assembly labels.  ARM64 has the
         * equivalent Limine map, projected once by zc_set_boot_memory_map().
         * Declare the stock names only after KernelA defines CMemE820. */
        if (!HashFind("MEM_E801", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<ARM64 E801 memory compatibility global>",
                           "extern U16 MEM_E801[2];");
        if (!HashFind("MEM_E820", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<ARM64 E820 memory compatibility global>",
                           "extern CMemE820 MEM_E820[256];");
        PrsBindCSymbol("MEM_E801", guest_mem_e801, 0);
        PrsBindCSymbol("MEM_E820", guest_mem_e820, 0);
    }
    if (!strcmp(path, "/Kernel/KernelC.HH"))
        /* The stock implementation lives in x86 Kernel/Memory sources; the
         * projection reports usable bytes from the current Limine map. */
        PrsBindCSymbol("MemBIOSTotal", host_mem_bios_total, 0);
    if (!strcmp(path, "/Kernel/KernelB.HH"))
        /* KernelB declares the stock page-granule symbol as external data.
         * ARM64 uses 4 KiB pages, so make the same name available to the
         * unchanged memory and DevInfo sources. */
        PrsBindCSymbol("mem_page_size", &guest_mem_page_size, 0);
    if (!strcmp(path, "/Kernel/KernelB.HH")) {
        /* Snapshot the live translation configuration into ordinary
         * source-visible globals. This follows the same working binding
         * path as mem_page_size without inventing x86 page-table values. */
        if (!HashFind("arm64_ttbr0_el1", Fs->hash_table, HTT_GLBL_VAR, 1))
            execute_source("<ARM64 translation-state globals>",
                "extern U64 arm64_ttbr0_el1, arm64_ttbr1_el1, "
                "arm64_tcr_el1, arm64_mair_el1;");
        guest_arm64_capture_translation_state();
        PrsBindCSymbol("arm64_ttbr0_el1", &guest_arm64_translation_state[0], 0);
        PrsBindCSymbol("arm64_ttbr1_el1", &guest_arm64_translation_state[1], 0);
        PrsBindCSymbol("arm64_tcr_el1", &guest_arm64_translation_state[2], 0);
        PrsBindCSymbol("arm64_mair_el1", &guest_arm64_translation_state[3], 0);
    }
    /* KernelB declares CallExtStr with the legacy _CALLEXTSTR varargs
     * convention. On AArch64 the native call trampoline accepts an argument
     * vector, so bind that declaration once it enters the live hash table.
     * This keeps stock callers (including MemoryRep and disk/startup hooks)
     * using the same name lookup and forwarded argument list. */
    CHashFun *call_ext_str = (CHashFun *)HashFind(
        "CallExtStr", Fs->hash_table, HTT_FUN, 1);
    if (call_ext_str && call_ext_str->import_name &&
        !strcmp(call_ext_str->import_name, "_CALLEXTSTR") &&
        (call_ext_str->base.base.type & HTF_EXTERN))
        PrsBindCSymbol("CallExtStr", host_call_ext_str, 3);
    CHashGlblVar *mem_heap_base = (CHashGlblVar *)HashFind(
        "mem_heap_base", Fs->hash_table, HTT_GLBL_VAR, 1);
    if (mem_heap_base && (mem_heap_base->base.type & HTF_EXTERN))
        PrsBindCSymbol("mem_heap_base", &guest_mem_heap_base, 0);
    CHashGlblVar *mem_heap_limit = (CHashGlblVar *)HashFind(
        "mem_heap_limit", Fs->hash_table, HTT_GLBL_VAR, 1);
    if (mem_heap_limit && (mem_heap_limit->base.type & HTF_EXTERN))
        PrsBindCSymbol("mem_heap_limit", &guest_mem_heap_limit, 0);
    if (!strcmp(path, "/Kernel/SerialDev/Message.ZC")) {
        /* Message.ZC's source MessageScan reads a key job's aux2 after
         * JobDel(tmpc) frees that job. Rebind the interactive readers after
         * compiling the upstream unit so app prompts consume the safe host
         * queue path, just like the graphical terminal's input probes. */
        PrsBindCSymbol("MessageScan", host_message_scan, 4);
        PrsBindCSymbol("MessageGet", host_message_get, 4);
        PrsBindCSymbol("FlushMessages", host_flush_messages, 1);
        PrsBindCSymbol("KeyScan", host_key_scan, 3);
        PrsBindCSymbol("KeyGet", host_key_get, 3);
        /* CharScan is defined in Message.ZC after the source implementation
         * of MessageScan. Direct source calls retain that implementation's
         * address even after the global MessageScan symbol is rebound above.
         * Give CharScan unique extern names bound to the safe host queue
         * readers, then recompile its stock down-then-up contract against
         * those names so keyboard prompts observe live key events. */
        execute_source("<ARM64 safe MessageScan declarations>",
            "extern I64 ZcSafeMessageScan(I64 *_arg1, I64 *_arg2, "
            "I64 mask, CTask *task); "
            "extern I64 ZcSafeMessageGet(I64 *_arg1, I64 *_arg2, "
            "I64 mask, CTask *task);");
        PrsBindCSymbol("ZcSafeMessageScan", host_message_scan, 4);
        PrsBindCSymbol("ZcSafeMessageGet", host_message_get, 4);
        int char_scan_compile_error = 0;
        (void)execute_source_mode("<ARM64 CharScan input rebind>",
            "I64 CharScan() { I64 arg1a, arg2a, arg1b, arg2b; "
            "if (!ZcSafeMessageScan(&arg1a, &arg2a, "
            "1 << MESSAGE_KEY_DOWN, Fs) || "
            "!arg1a) return 0; else do "
            "ZcSafeMessageGet(&arg1b, &arg2b, "
            "1 << MESSAGE_KEY_UP, Fs); "
            "while (!arg1b); return arg1a; }",
            0, 0, NULL, 0, 0, 1, &char_scan_compile_error);
        if (char_scan_compile_error) {
            if (registered) guest_unwind_leave(&load.unwind);
            else free(src);
            return -1;
        }
    }
    if (!strcmp(path, "/System/TaskBridge.ZC")) {
        /* TaskBridge's early hash helpers must use the managed task-table
         * adapters. Binding the stock Hash* names is too late when those
         * names were already imported by the bootstrap compiler. */
        PrsBindCSymbol("ZcGuestHashTableNew", host_hash_table_new, 2);
        PrsBindCSymbol("ZcGuestHashTableDel", host_hash_table_del, 1);
        PrsBindCSymbol("ZcGuestHashFind", host_hash_find, 4);
        PrsBindCSymbol("ZcGuestHashFindLocal", host_hash_find_local, 4);
        PrsBindCSymbol("ZcGuestHashAdd", host_hash_add, 2);
        PrsBindCSymbol("ZcGuestFramePtrRemove", host_frame_ptr_remove, 2);
        /* Keep the source-backed tS() function intact here. Binding a global
         * with the same name shadows the zero-argument clock function and
         * freezes elapsed-time reads at the last TimeCal update. */
        PrsBindCSymbol("ProgressBarsReset", host_progress_reset, 1);
        CHashFun *recalc = (CHashFun *)HashFind("DocRecalc", Fs->hash_table,
                                               HTT_FUN, 1);
        guest_doc_recalc_stub = recalc ? recalc->fun_ptr : NULL;
        PrsBindCSymbol("ZcCtrlAltMapPrint", host_ctrl_alt_map_print, 2);
        PrsBindCSymbol("ZcKeyMapFamilyPrint", host_keymap_family_print, 3);
        PrsBindCSymbol("ZcDocRecalc", host_doc_recalc, 2);
        /* TaskBridge declares the generic file API before defining DocRead /
         * DocWrite.  Bind it as soon as those declarations exist, just like
         * the bridge helpers below, so calls compiled in TaskBridge resolve. */
        PrsBindCSymbol("FileRead", host_file_read, 3);
        PrsBindCSymbol("FileWrite", host_file_write, 5);
        PrsBindCSymbol("ZcSys", host_sys, 3);
        PrsBindCSymbol("ZcSystemTask", host_system_task, 0);
        /* StartOS uses TaskBridge before the separate KTask source unit
         * publishes its usual binding. Resolve the stock TaskValidate
         * declaration here so early derived-task updates cannot call its
         * unresolved bootstrap stub. */
        PrsBindCSymbol("TaskValidate", host_task_validate, 1);
        /* StartOS creates the window-manager task immediately after
         * MakeSystem. Kernel.PRJ normally binds stock Spawn before that
         * source runs; direct StartOS execution needs the same binding here. */
        PrsBindCSymbol("Spawn", host_spawn, 7);
        /* The extracted stock UserTask loop can issue TaskWait while
         * MakeSystem is still loading. Publish the ARM64 scheduler adapter
         * with TaskBridge's declaration instead of waiting for KTask. */
        PrsBindCSymbol("TaskWait", host_task_wait, 2);
        PrsBindCSymbol("ZcTaskWaitTimeout", host_task_wait_timeout, 3);
        PrsBindCSymbol("ZcTabletSample", host_zc_tablet_sample, 0);
        PrsBindCSymbol("ZcGrUpdateTaskWin", host_gr_update_task_win, 1);
        PrsBindCSymbol("KbdMessagesQueue", host_kbd_messages_queue, 0);
        PrsBindCSymbol("TaskMessage", host_task_message, 6);
        /* PopUp's server bridge probes the source-backed desktop loop before
         * UserTask.ZC is loaded, so make dynamic source calls available at
         * the initial TaskBridge load as well. */
        PrsBindCSymbol("ZcCallExtStr", host_call_ext_str_zero, 1);
        PrsBindCSymbol("ZcSourceDirExists", host_file_dir_exists, 1);
        PrsBindCSymbol("ZcSourcePath", host_source_path, 1);
        PrsBindCSymbol("ZcSourceWritable", host_source_writable, 1);
        PrsBindCSymbol("ZcSourceHasOverride", host_source_has_override, 1);
        PrsBindCSymbol("ZcSourceMetaGet", host_source_meta_get, 3);
        PrsBindCSymbol("ZcSourceMetaSet", host_source_meta_set, 3);
        PrsBindCSymbol("ZcDocInputBytes", host_doc_input_bytes, 3);
        /* StartOS can execute stock ExeDoc while MakeSystem is still
         * loading, before the later UserTask module. TaskBridge already
         * declares these compiler hooks, so resolve their extern slots at
         * this boundary just as the full shell does when UserTask loads. */
        PrsBindCSymbol("ZcUserCompCtrlNew", host_user_compiler_new, 2);
        PrsBindCSymbol("ZcUserCompCtrlDel", host_user_compiler_del, 1);
        PrsBindCSymbol("ZcUserLex", host_user_lex, 1);
        PrsBindCSymbol("ZcUserStatement2Bin", host_user_statement, 2);
        PrsBindCSymbol("ZcUserCodeFree", host_user_code_free, 2);
        PrsBindCSymbol("ZcUserPromptSet", host_user_prompt_set, 1);
        PrsBindCSymbol("ZcUserOutputSet", host_user_output_set, 1);
        PrsBindCSymbol("ZcUserTerminalAttach", host_user_terminal_attach, 2);
        PrsBindCSymbol("ZcUserPutExcept", host_user_put_except, 0);
        PrsBindCSymbol("ZcUserInputComplete", host_user_input_complete, 1);
        PrsBindCSymbol("Cd", host_cd, 2);
        PrsBindCSymbol("DirCur", host_dir_cur, 2);
        CHashGlblVar *blkdev = (CHashGlblVar *)HashFind(
            "blkdev", Fs->hash_table, HTT_GLBL_VAR, 1);
        CHashClass *blkdev_class = (CHashClass *)HashFind(
            "CBlkDevGlobals", Fs->hash_table, HTT_CLASS, 1);
        CMemberLst *home = blkdev_class ? MemberFind("home_dir", blkdev_class) : NULL;
        if (!blkdev || !blkdev->data_addr || !home || home->off < 0 ||
            home->off + 8 > blkdev_class->sz)
            zc_fail("pinned home directory globals missing");
        guest_home_dir_ptr = (char **)((unsigned char *)blkdev->data_addr + home->off);
        PrsBindCSymbol("ZcSourceFileAt", host_source_file_at, 4);
        PrsBindCSymbol("ZcRamFileAt", host_ram_file_at, 4);
        PrsBindCSymbol("ZcRamVolumeFormat", host_ram_volume_format, 1);
        PrsBindCSymbol("ZcVirtualFileDelete", host_virtual_file_delete, 1);
        PrsBindCSymbol("ZcVirtualDirDelete", host_virtual_dir_delete, 1);
        PrsBindCSymbol("ZcRedSeaFileAt", host_redsea_file_at, 5);
        PrsBindCSymbol("ZcRedSeaDirAt", host_redsea_dir_at, 5);
        PrsBindCSymbol("ZcSourceVolumeStats", host_source_volume_stats, 2);
        PrsBindCSymbol("ZcSourceMetaGet", host_source_meta_get, 3);
        PrsBindCSymbol("ZcSourceMetaSet", host_source_meta_set, 3);
        PrsBindCSymbol("ZcRawDiskSectors", host_raw_disk_sectors, 0);
        PrsBindCSymbol("ZcRawDiskRead", host_raw_disk_read, 3);
        PrsBindCSymbol("ZcRawDiskWrite", host_raw_disk_write, 3);
        PrsBindCSymbol("ZcRawRedSeaGeometry", host_raw_redsea_geometry, 2);
        PrsBindCSymbol("LowPass1", host_low_pass1, 4);
        /* These functions were pre-registered before TaskBridge introduced
         * their extern declarations, so bind them again now that the symbols
         * and relocation slots exist. */
        PrsBindCSymbol("ZcMouseStateUpdate", host_mouse_state_update, 5);
        PrsBindCSymbol("ZcMouseButtonsUpdate", host_mouse_buttons_update, 2);
        PrsBindCSymbol("ZcActiveGrGlobals", host_active_gr_globals, 0);
        PrsBindCSymbol("ZcActiveMouseGlobals", host_active_mouse_globals, 0);
        PrsBindCSymbol("ZcActiveMouseHardGlobals",
                       host_active_mouse_hard_globals, 0);
        PrsBindCSymbol("ZcActiveWinMgrGlobals", host_active_winmgr_globals, 0);
        PrsBindCSymbol("ZcSetWinMgrTask", host_set_winmgr_task, 1);
        PrsBindCSymbol("ExePrint2", host_exe_print2, 3);
        PrsBindCSymbol("ExePutS", host_exe_puts, 4);
        PrsBindCSymbol("ExePutS2", host_exe_puts2, 3);
        PrsBindCSymbol("LastFun", host_last_fun, 2);
    }
    if (!strcmp(path, "/Kernel/Job.ZC"))
        execute_source("<system execution bridge>",
            "I64 Sys(U8 *format,...){return ZcSys(format,argc,argv);}");
    if (!strcmp(path, "/System/ServerTask.ZC")) {
        PrsBindCSymbol("ZcSystemTaskStart", host_system_task_start, 1);
        PrsBindCSymbol("ZcServerJobsHandler", host_server_jobs_handler, 1);
    }
    if (!strcmp(path, "/System/UserTask.ZC")) {
        PrsBindCSymbol("ZcCallExtStr", host_call_ext_str_zero, 1);
        PrsBindCSymbol("ZcUserCompCtrlNew", host_user_compiler_new, 2);
        PrsBindCSymbol("ZcUserCompCtrlDel", host_user_compiler_del, 1);
        PrsBindCSymbol("ZcUserLex", host_user_lex, 1);
        PrsBindCSymbol("ZcUserStatement2Bin", host_user_statement, 2);
        PrsBindCSymbol("ZcUserCodeFree", host_user_code_free, 2);
        PrsBindCSymbol("ZcUserPromptSet", host_user_prompt_set, 1);
        PrsBindCSymbol("ZcUserOutputSet", host_user_output_set, 1);
        PrsBindCSymbol("ZcUserTerminalAttach", host_user_terminal_attach, 2);
        PrsBindCSymbol("ZcUserPutExcept", host_user_put_except, 0);
        PrsBindCSymbol("ZcUserInputComplete", host_user_input_complete, 1);
        /* Compile this guest wrapper only after the UserTask C hooks have
         * concrete bindings. TaskBridge loads earlier, when these externs
         * still point at unresolved call stubs. */
        execute_source("<CompileDemo expression bridge>",
            "F64 ZcEvalExpression(U8 *source) {"
            " U8 *terminated=MStrPrint(\"%s;\",source);"
            " CCompCtrl *cc=ZcUserCompCtrlNew(terminated); Free(terminated);"
            " I64 type;"
            " U8 *machine_code; F64 result=0; ZcUserLex(cc);"
            " machine_code=ZcUserStatement2Bin(cc,&type);"
            " if(machine_code) { if(type==RT_F64)"
            " result=Call(machine_code)(F64);"
            " else result=ToF64(Call(machine_code));"
            " ZcUserCodeFree(cc,machine_code); }"
            " ZcUserCompCtrlDel(cc); return result; }");
    }
    if (!strcmp(path, "/System/GuiTerminal.ZC")) {
        PrsBindCSymbol("ZcGuiShellExec", host_gui_shell_exec, 1);
        PrsBindCSymbol("ZcSourceEditorOverlayRender",
                       zc_source_editor_overlay_render, 0);
    }
    if (!strcmp(path, "/System/DolDoc/DocCompiler.ZC")) {
        CHashClass *input = (CHashClass *)HashFind("CArmDocInput", Fs->hash_table, HTT_CLASS, 1);
        if (!input || !task_field(input, "doc", 8, 0) ||
            !task_field(input, "entry", 8, 8) || !task_field(input, "line", 8, 16))
            zc_fail("private DolDoc input layout mismatch");
        PrsBindCSymbol("ZcUserDocAttach", host_user_doc_attach, 5);
    }
    if (!strcmp(path, "/Kernel/KeyDev.ZC")) {
        CHashFun *put = (CHashFun *)HashFind("PutKey", Fs->hash_table, HTT_FUN, 1);
        if (put && put->fun_ptr && put->argc == 2 &&
            !(put->base.base.type & HTF_EXTERN))
            guest_keydev_put_key = put->fun_ptr;
    }
    if (!strcmp(path, "/Kernel/KTask.ZC")) {
        PrsBindCSymbol("ZcCallNOnStack", host_call_n_on_stack, 5);
        PrsBindCSymbol("ZcCallExtStr", host_call_ext_str_zero, 1);
        PrsBindCSymbol("ZcTaskValidate", host_task_validate, 1);
        PrsBindCSymbol("ZcTaskKill", host_kill, 3);
        PrsBindCSymbol("ZcSpawn", host_spawn, 7);
    }
    /* Source units can introduce fresh extern declarations after KernelC.HH
     * has been parsed. Rebind the timer hook after each unit so those calls
     * resolve to the same host implementation as the kernel declaration. */
    PrsBindCSymbol("MouseSet", host_mouse_set, 5);
    PrsBindCSymbol("SleepUntil", host_sleep_until, 1);
    /* Bootstrap and stock source units may redeclare the clock after
     * KernelC.HH has installed its first binding. Keep late extern aliases
     * for the shared ZealOS TimeCal service attached to the same host clock.
     * PrsBindCSymbol leaves an already-defined guest implementation alone. */
    PrsBindCSymbol("TimeCal", host_time_cal, 0);
    PrsBindCSymbol("Clamp", host_clamp_f64, 3);
    PrsBindCSymbol("Max", host_max_f64, 2);
    PrsBindCSymbol("MaxI64", host_max_i64, 2);
    PrsBindCSymbol("MinI64", host_min_i64, 2);
    PrsBindCSymbol("MaxU64", host_max_u64, 2);
    PrsBindCSymbol("MinU64", host_min_u64, 2);
    if (!strcmp(path, "/Kernel/KernelC.HH")) {
        if (!guest_rev_bits_ready) {
            for (unsigned i = 0; i < 256; i++) {
                uint8_t reversed = 0;
                for (unsigned bit = 0; bit < 8; bit++)
                    if (i & (1u << (7 - bit)))
                        reversed |= (uint8_t)(1u << bit);
                guest_rev_bits[i] = reversed;
            }
            guest_rev_bits_ready = 1;
        }
        PrsBindCSymbol("rev_bits_table", &guest_rev_bits_ptr, 0);
        /* KernelC introduces the pinned case-insensitive string externs.
         * Bind after their declarations exist so source-backed modules can
         * compile against the same ASCII matching semantics as ZealOS. */
        PrsBindCSymbol("StrNICompare", host_str_nicompare, 3);
        PrsBindCSymbol("StrICompare", host_str_icompare, 2);
        PrsBindCSymbol("StrIMatch", host_str_imatch, 2);
        PrsBindCSymbol("StrMatch", host_str_match, 2);
        /* KernelC declares the compiler's ordered hash insertion primitive. */
        PrsBindCSymbol("HashAddAfter", host_hash_add_after, 3);
        PrsBindCSymbol("HashStr", host_guest_hash_str, 1);
        /* The stock Hash application calls the compiler's logical entry-size
         * helper from CompilerB.HH. The ARM64 compiler does not load that
         * self-hosted compiler header, so expose the compatible hash-record
         * adapter here with the declarations that stock startup makes global. */
        execute_source("<ARM64 HashEntrySize declaration>",
                       "extern I64 HashEntrySize(CHashSrcSym *tmph);");
        PrsBindCSymbol("HashEntrySize", host_hash_entry_size, 1);
        /* Keep the stock PCI report read-only. UTM's mapped ECAM and the
         * Pi's guarded downstream config window share this backend. */
        guest_sys_pci_buses = zc_pci_bus_count();
        guest_sys_pci_services = 0;
        PrsBindCSymbol("sys_pci_buses", &guest_sys_pci_buses, 0);
        PrsBindCSymbol("sys_pci_services", &guest_sys_pci_services, 0);
        PrsBindCSymbol("PCIReadU32", host_pci_read_u32, 4);
        PrsBindCSymbol("PCIReadU16", host_pci_read_u16, 4);
        PrsBindCSymbol("PCIReadU8", host_pci_read_u8, 4);
        /* Keep the compiler's single-table lookup distinct from HashFind,
         * which also walks the CHashTable::next chain. */
        PrsBindCSymbol("HashSingleTableFind", host_hash_single_table_find, 4);
        PrsBindCSymbol("FileRead", host_file_read, 3);
        PrsBindCSymbol("FileWrite", host_file_write, 5);
        PrsBindCSymbol("Cd", host_cd, 2);
        PrsBindCSymbol("DirCur", host_dir_cur, 2);
        PrsBindCSymbol("Sound", host_sound, 1);
        PrsBindCSymbol("Beep", host_beep, 2);
        PrsBindCSymbol("SoundReset", host_sound_reset, 0);
        PrsBindCSymbol("ScreenCast", host_screencast, 3);
        execute_source("<ScreenCast timestamp declaration>",
                       "extern CDate ZcScreenCastNow();");
        PrsBindCSymbol("ZcScreenCastNow", host_screencast_now, 0);
        /* Keep tone conversion available to unchanged speaker-dependent
         * programs even though this framebuffer target has no audio device. */
        PrsBindCSymbol("Freq2Ona", host_freq2ona, 1);
        PrsBindCSymbol("Ona2Freq", host_ona2freq, 1);
        /* counts is declared here, not in KernelB.HH; bind after declaration
         * so the generic extern-data binder can resolve the symbol. */
        CHashGlblVar *spawned_tasks = (CHashGlblVar *)HashFind(
            "sys_num_spawned_tasks", Fs->hash_table, HTT_GLBL_VAR, 1);
        if (!spawned_tasks)
            zc_fail("KernelC task serial declaration missing");
        PrsBindCSymbol("sys_num_spawned_tasks", &guest_task_serial, 0);
        if (!spawned_tasks->data_addr)
            zc_fail("KernelC task serial binding failed");
        PrsBindCSymbol("counts", &guest_counts, 0);
        PrsBindCSymbol("TimeCal", host_time_cal, 0);
        PrsBindCSymbol("FifoU8New", host_fifo_u8_new, 2);
        PrsBindCSymbol("FifoU8Del", host_fifo_u8_del, 1);
        PrsBindCSymbol("FifoU8Insert", host_fifo_u8_insert, 2);
        PrsBindCSymbol("FifoU8Remove", host_fifo_u8_remove, 2);
        PrsBindCSymbol("FifoU8Peek", host_fifo_u8_peek, 2);
        PrsBindCSymbol("FifoU8Flush", host_fifo_u8_flush, 1);
        PrsBindCSymbol("FifoU8Count", host_fifo_u8_count, 1);
        PrsBindCSymbol("FifoI64New", host_fifo_i64_new, 2);
        PrsBindCSymbol("FifoI64Del", host_fifo_i64_del, 1);
        PrsBindCSymbol("FifoI64Ins", host_fifo_i64_insert, 2);
        PrsBindCSymbol("FifoI64Remove", host_fifo_i64_remove, 2);
        PrsBindCSymbol("FifoI64Peek", host_fifo_i64_peek, 2);
        PrsBindCSymbol("FifoI64Flush", host_fifo_i64_flush_full, 1);
        PrsBindCSymbol("FifoI64Count", host_fifo_i64_count, 1);
        CHashClass *kbd = (CHashClass *)HashFind("CKbdStateGlobals",
                                                  Fs->hash_table, HTT_CLASS, 1);
        if (!kbd || kbd->sz <= 0 || kbd->sz > (1 << 20))
            zc_fail("invalid CKbdStateGlobals layout");
        guest_kbd_state = calloc(1, kbd->sz);
        if (!guest_kbd_state)
            zc_fail("keyboard compatibility storage allocation failed");
        PrsBindCSymbol("kbd", guest_kbd_state, 0);
        CHashClass *autocomplete = (CHashClass *)HashFind(
            "CAutoCompleteGlobals", Fs->hash_table, HTT_CLASS, 1);
        if (!autocomplete || autocomplete->sz <= 0 || autocomplete->sz > (1 << 20))
            zc_fail("invalid CAutoCompleteGlobals layout");
        guest_autocomplete_state = calloc(1, autocomplete->sz);
        if (!guest_autocomplete_state)
            zc_fail("autocomplete compatibility storage allocation failed");
        PrsBindCSymbol("ac", guest_autocomplete_state, 0);
        PrsBindCSymbol("sys_task_being_screen_updated",
                       &guest_task_being_screen_updated, 0);
        CHashClass *screencast = (CHashClass *)HashFind(
            "CScreenCastGlobals", Fs->hash_table, HTT_CLASS, 1);
        if (!screencast || screencast->sz <= 0 || screencast->sz > (1 << 20))
            zc_fail("invalid CScreenCastGlobals layout");
        guest_screencast_state = calloc(1, screencast->sz);
        if (!guest_screencast_state)
            zc_fail("screencast compatibility storage allocation failed");
        PrsBindCSymbol("screencast", guest_screencast_state, 0);
        bind_screencast_layout();
        unsigned char *screencast_head =
            (unsigned char *)guest_screencast_state +
            guest_screencast_layout.sound_head_off;
        void *screencast_self = screencast_head;
        memcpy(screencast_head + guest_screencast_layout.sound_next_off,
               &screencast_self, sizeof(screencast_self));
        memcpy(screencast_head + guest_screencast_layout.sound_last_off,
               &screencast_self, sizeof(screencast_self));
        PrsBindCSymbol("fp_set_std_palette", &guest_fp_set_std_palette, 0);
        /* KTask's floating-point control hook is optional, matching the
         * upstream null check before dispatch. Keep null storage available
         * to source modules that declare it as extern data. */
        PrsBindCSymbol("fp_update_ctrls", &guest_fp_update_ctrls, 0);
        CHashClass *text = (CHashClass *)HashFind("CTextGlobals", Fs->hash_table,
                                                   HTT_CLASS, 1);
        if (!text || text->sz < 48 ||
            !task_field(text, "rows", 8, 32) ||
            !task_field(text, "cols", 8, 40))
            zc_fail("pinned CTextGlobals layout mismatch");
        guest_text_globals[4] = guest_fb_height / 8;
        guest_text_globals[5] = guest_fb_width / 8;
        init_guest_gr_tables();
        guest_text_globals[6] = (uint64_t)(uintptr_t)guest_gr_font;
        guest_text_globals[7] = (uint64_t)(uintptr_t)guest_gr_aux_font;
        PrsBindCSymbol("text", guest_text_globals, 0);
        /* KernelC redeclares the bootstrap heap calls with ZealOS's real
         * CTask* parameter types and _MALLOC/_FREE import names. Rebind
         * after those declarations so the ARM backend sees callable host
         * implementations instead of unresolved x86 import labels. */
        PrsBindCSymbol("MAlloc", host_malloc, 2);
        PrsBindCSymbol("CAlloc", host_calloc, 2);
        PrsBindCSymbol("MAllocAligned", host_malloc_aligned, 4);
        PrsBindCSymbol("CAllocAligned", host_calloc_aligned, 4);
        PrsBindCSymbol("Free", host_free, 1);
        PrsBindCSymbol("MSize", host_msize, 1);
        PrsBindCSymbol("MSize2", host_msize, 1);
        PrsBindCSymbol("MHeapCtrl", host_mheap_ctrl, 1);
        PrsBindCSymbol("ZcManagedAllocationSize", host_managed_allocation_size, 1);
        /* KernelC declares keyboard shortcut registration after KernelB has
         * bound the guest task bridge. Keep early Win.ZC initialization from
         * dispatching into the unresolved-symbol sentinel. */
        PrsBindCSymbol("CtrlAltCBSet", host_ctrl_alt_cb_set, 5);
        /* SpriteRaster references CTextGlobals.text.font. Load it only after
         * KernelC declares and binds that global. */
        if (load_inner("/System/Gr/SpriteRaster.ZC"))
            zc_fail("sprite raster bridge source missing");
    }
    if (!strcmp(path, "/Tests/CompilerKernelInitGlobals.ZC"))
        PrsBindCSymbol("PopCount", host_pop_count, 1);
    if (!strcmp(path, "/Kernel/KernelB.HH")) {
        bind_guest_task();
        guest_bind_cpu_structs();
        PrsBindCSymbol("sys_boot_src", &guest_boot_source, 0);
        /* KernelB introduces this extern after the early host bindings run.
         * Rebind now that its CDate declaration exists. */
        PrsBindCSymbol("sys_compile_time", &guest_sys_compile_time, 0);
        CHashGlblVar *compile_time = (CHashGlblVar *)HashFind(
            "sys_compile_time", Fs->hash_table, HTT_GLBL_VAR, 1);
        if (!compile_time || !compile_time->data_addr)
            zc_fail("KernelB compile-time date binding failed");
        /* KernelB exposes global CBlkPool counters to reports and diagnostics.
         * Keep an ABI-sized view backed by the bridge's real fixed arenas;
         * the free-list pointers stay empty because allocations are managed by
         * arena_alloc above, not by upstream CMemBlk lists. */
        CHashClass *pool = (CHashClass *)HashFind("CBlkPool", Fs->hash_table,
                                                   HTT_CLASS, 1);
        CMemberLst *pool_alloced, *pool_used;
        if (!pool || pool->sz <= 0 || pool->sz > (1 << 20) ||
            !(pool_alloced = MemberFind("alloced_u8s", pool)) ||
            !(pool_used = MemberFind("used_u8s", pool)) ||
            pool_alloced->off < 0 || pool_used->off < 0 ||
            (size_t)pool_alloced->off + sizeof(uint64_t) > (size_t)pool->sz ||
            (size_t)pool_used->off + sizeof(uint64_t) > (size_t)pool->sz)
            zc_fail("pinned CBlkPool layout mismatch");
        guest_pool_alloced_off = (size_t)pool_alloced->off;
        guest_pool_used_off = (size_t)pool_used->off;
        if (!guest_sys_data_bp)
            guest_sys_data_bp = calloc(1, (size_t)pool->sz);
        if (!guest_sys_code_bp)
            guest_sys_code_bp = calloc(1, (size_t)pool->sz);
        if (!guest_sys_data_bp || !guest_sys_code_bp)
            zc_fail("CBlkPool compatibility storage allocation failed");
        PrsBindCSymbol("sys_data_bp", &guest_sys_data_bp, 0);
        PrsBindCSymbol("sys_code_bp", &guest_sys_code_bp, 0);
        sync_guest_system_pools();
        /* ZealOS's Call invokes a zero-argument JIT entry point. Rebind it
         * after KernelB declares the _CALL import. */
        PrsBindCSymbol("Call", host_call, 1);
        // MultiProc.ZC assigns sys_task->gs = cpu_structs before it spawns
        // normal tasks; KTask.ZC then copies parent->gs into each child.
        /* KernelB exposes the firmware framebuffer contract to ZealOS source. */
        /* Limine exposes the active framebuffer mode, not the legacy VBE
         * mode catalogue. Report that one supported mode to source utilities. */
        guest_bind_framebuffer_globals();
        if (load_inner("/System/TaskBridge.ZC"))
            zc_fail("task bridge source missing");
        CHashClass *form_field = (CHashClass *)HashFind(
            "CArmDocFormField", Fs->hash_table, HTT_CLASS, 1);
        if (!form_field || form_field->sz != sizeof(struct arm_doc_form_field) ||
            !task_field(form_field, "format", 8, 0) ||
            !task_field(form_field, "is_internal", 8, 56))
            zc_fail("form reflection ABI mismatch");
        CHashClass *rep_field = (CHashClass *)HashFind(
            "CArmClassRepField", Fs->hash_table, HTT_CLASS, 1);
        if (!rep_field || rep_field->sz != sizeof(struct arm_class_rep_field) ||
            !task_field(rep_field, "name", 8, 0) ||
            !task_field(rep_field, "is_internal", 8, 48))
            zc_fail("ClassRep reflection ABI mismatch");
        CHashClass *class_meta_field = (CHashClass *)HashFind(
            "CArmClassMetaField", Fs->hash_table, HTT_CLASS, 1);
        if (!class_meta_field ||
            class_meta_field->sz != sizeof(struct arm_class_meta_field) ||
            !task_field(class_meta_field, "name", 8, 0) ||
            !task_field(class_meta_field, "offset", 8, 16) ||
            !task_field(class_meta_field, "percentile", 8, 48) ||
            !task_field(class_meta_field, "output_fun", 8, 56))
            zc_fail("ClassMeta reflection ABI mismatch");
        PrsBindCSymbol("ZcGrTextUpdate", host_gr_text_update, 0);
        PrsBindCSymbol("ZcWinMouseUpdate", host_win_mouse_update, 0);
        PrsBindCSymbol("ZcGrScreenUpdate", host_gr_screen_update, 0);
        PrsBindCSymbol("ZcGrScreenFullUpdate", host_gr_screen_full_update, 0);
        PrsBindCSymbol("ZcGrUpdateTasks", host_gr_update_tasks, 0);
        PrsBindCSymbol("ZcGrUpdateTaskWin", host_gr_update_task_win, 1);
        PrsBindCSymbol("ZcODEsUpdate", host_ode_update_task, 1);
        PrsBindCSymbol("ZcGrUpdateTaskODEs", host_gr_update_task_odes, 1);
        PrsBindCSymbol("DistSqrI64", host_dist_sqr_i64, 4);
        PrsBindCSymbol("SwapU16", host_swap_u16, 2);
        PrsBindCSymbol("SwapU32", host_swap_u32, 2);
        PrsBindCSymbol("SwapU8", host_swap_u8, 2);
        PrsBindCSymbol("ClampI64", host_clamp_i64, 3);
        PrsBindCSymbol("ZcDefineMirror", host_define_mirror, 2);
        PrsBindCSymbol("ZcLexDefineText", host_lex_define_text, 1);
        PrsBindCSymbol("ZcTaskLexDefineText", host_task_lex_define_text, 2);
        /* The bridge declares counts for KernelB-stage task tests. KernelC
         * later rebinds the same object after its own declaration is loaded. */
        PrsBindCSymbol("counts", &guest_counts, 0);
        PrsBindCSymbol("MemCompare", host_compare, 3);
        PrsBindCSymbol("MemCopy", host_copy, 3);
        PrsBindCSymbol("MemSet", host_set, 3);
        PrsBindCSymbol("MemSetU32", host_memset_u32, 3);
        PrsBindCSymbol("MemSetU16", host_memset_u16, 3);
        PrsBindCSymbol("MemSetI64", host_memset_i64, 3);
        PrsBindCSymbol("Sqrt", host_sqrt, 1);
        PrsBindCSymbol("Sqr", host_sqr_f64, 1);
        PrsBindCSymbol("SqrU64", host_sqr_i64, 1);
        PrsBindCSymbol("Ceil", host_ceil, 1);
        PrsBindCSymbol("Floor", host_floor, 1);
        PrsBindCSymbol("Sign", host_sign_f64, 1);
        PrsBindCSymbol("Round", host_round_f64, 1);
        PrsBindCSymbol("Exp", host_exp, 1);
        PrsBindCSymbol("Ln", host_ln, 1);
        PrsBindCSymbol("Log10", host_log10, 1);
        PrsBindCSymbol("ZcSinF64", host_sin_f64, 1);
        PrsBindCSymbol("ZcCosF64", host_cos_f64, 1);
        PrsBindCSymbol("Sin", host_sin_f64, 1);
        PrsBindCSymbol("Cos", host_cos_f64, 1);
        PrsBindCSymbol("Arg", host_arg_f64, 2);
        PrsBindCSymbol("ZcWrapF64", host_wrap_f64, 2);
        PrsBindCSymbol("ZcMonotonicNs", host_monotonic_ns, 0);
        PrsBindCSymbol("ZcUnixTimeNs", host_unix_time_ns, 0);
        PrsBindCSymbol("ZcBootClockAvailable", host_boot_clock_available, 0);
        PrsBindCSymbol("ZcDocFormField", host_doc_form_field, 3);
        PrsBindCSymbol("ZcClassRepSize", host_class_rep_size, 2);
        PrsBindCSymbol("ZcClassRepField", host_class_rep_field, 4);
        PrsBindCSymbol("ZcClassMetaField", host_class_meta_field, 3);
        PrsBindCSymbol("ZcTryEnter", host_sys_try, 0);
        PrsBindCSymbol("ZcTryLeave", host_sys_untry, 0);
        PrsBindCSymbol("ZcTryCatchEnd", host_end_catch, 0);
        PrsBindCSymbolNaked("AIWNIOS_SetJmp", zc_setjmp, 1);
        PrsBindCSymbol("throw", host_guest_throw, 2);
        PrsBindCSymbol("ExePrint", host_exe_print, 3);
        PrsBindCSymbol("ExePrint2", host_exe_print2, 3);
        PrsBindCSymbol("Print", host_print, 3);
        PrsBindCSymbol("PrintErr", host_print_err, 3);
        PrsBindCSymbol("StreamPrint", host_stream_print, 3);
        PrsBindCSymbol("ZcGuiShellExec", host_gui_shell_exec, 1);
        PrsBindCSymbol("StrPrintJoin", host_str_print_join, 4);
        PrsBindCSymbol("PutKey", host_put_key, 2);
        PrsBindCSymbol("StrLen", host_str_len, 1);
        PrsBindCSymbolNaked("TaskCaller", zc_task_caller_entry, 3);
        PrsBindCSymbol("UnusedStack", host_unused_stack, 1);
        PrsBindCSymbol("RFlagsPush", host_rflags_push, 0);
        PrsBindCSymbol("RFlagsPop", host_rflags_pop, 0);
        PrsBindCSymbol("KbdMouseHandler", host_kbd_mouse_handler, 2);
        PrsBindCSymbol("ZcTabletSample", host_zc_tablet_sample, 0);
        PrsBindCSymbol("KbdMessagesQueue", host_kbd_messages_queue, 0);
        PrsBindCSymbol("Spawn", host_spawn, 7);
        PrsBindCSymbol("Yield", host_task_yield, 0);
        PrsBindCSymbol("TaskFocusNext", host_task_focus_next, 0);
        PrsBindCSymbol("TaskValidate", host_task_validate, 1);
        PrsBindCSymbol("Suspend", host_suspend, 2);
        PrsBindCSymbol("IsSuspended", host_is_suspended, 1);
        PrsBindCSymbol("Kill", host_kill, 3);
        PrsBindCSymbol("BirthWait", host_birth_wait, 2);
        PrsBindCSymbol("DeathWait", host_death_wait, 2);
        PrsBindCSymbol("TaskWait", host_task_wait, 2);
        PrsBindCSymbol("ZcTaskWaitTimeout", host_task_wait_timeout, 3);
        PrsBindCSymbol("Sleep", host_sleep, 1);
        PrsBindCSymbol("Exit", host_task_exit, 0);
        PrsBindCSymbol("TaskEndNow", host_task_exit, 0);
        PrsBindCSymbol("TaskMessage", host_task_message, 6);
        PrsBindCSymbol("MessagePost", host_message_post, 5);
        PrsBindCSymbol("MessagePostWait", host_message_post_wait, 5);
        PrsBindCSymbol("Message", host_message_self, 4);
        PrsBindCSymbol("JobDel", host_job_del, 1);
        PrsBindCSymbol("MessageScan", host_message_scan, 4);
        PrsBindCSymbol("MessageGet", host_message_get, 4);
        PrsBindCSymbol("ZcMessageGetTimeout", host_message_get_timeout, 5);
        PrsBindCSymbol("FlushMessages", host_flush_messages, 1);
        PrsBindCSymbol("KeyScan", host_key_scan, 3);
        PrsBindCSymbol("KeyGet", host_key_get, 3);
        PrsBindCSymbol("TaskExe", host_task_exe, 4);
        PrsBindCSymbol("TaskText", host_task_text, 4);
        PrsBindCSymbol("JobQueue", host_job_queue, 8);
        PrsBindCSymbol("SpawnQueue", host_spawn_queue, 7);
        PrsBindCSymbol("JobsHandler", host_jobs_handler, 2);
        PrsBindCSymbol("JobResScan", host_job_res_scan, 2);
        PrsBindCSymbol("JobResGet", host_job_res_get, 1);
        /* ZealOS CHash/CHashTable layout matches Aiwnios; guest DEFINE entries
         * use ZealOS HTT_* bits on the guest Fs->hash_table. */
        PrsBindCSymbol("HashTableNew", host_hash_table_new, 2);
        PrsBindCSymbol("HashTableDel", host_hash_table_del, 1);
        PrsBindCSymbol("HashFind", host_hash_find, 4);
        PrsBindCSymbol("HashAdd", host_hash_add, 2);
    }
    if (!strcmp(path, "/Kernel/KTask.ZC")) {
        /* The ARM64 KTask overlay declares these hooks in the source being
         * compiled. Bind after that declaration exists so TaskInit's calls
         * receive callable host addresses. */
        PrsBindCSymbol("ZcTaskFpuInit", host_task_fpu_init, 1);
        PrsBindCSymbol("ZcTaskStrNew", host_task_str_new, 2);
    }
    if (registered) guest_unwind_leave(&load.unwind);
    else free(src);
    loaded_modules++;
    printf("zc: loaded %s\n", path);
    return 0;
}
static int load_inner(const char *path) {
    return load_source_path(path, 0, 0);
}
/* Shell commands are the final recoverable guest-exception boundary. Keep
 * the native guard from pointing at an abandoned C stack after a guest throw.
 * Host invariant failures still invalidate the session through zc_fail. */
struct command_scope {
    struct guest_unwind unwind;
    struct guest_fiber *owner;
};
static void command_cleanup(struct guest_unwind *scope) {
    (void)scope;
    guarded = 0;
}
static void command_enter(struct command_scope *command, jmp_buf *landing) {
    command->owner = guest_task_bound ? &guest_fibers[guest_current] : NULL;
    if (command->owner)
        guest_unwind_enter(&command->unwind, command_cleanup, landing);
}
static void command_leave(struct command_scope *command) {
    if (command->owner)
        guest_unwind_leave(&command->unwind);
    guarded = 0;
}
static int command_exception(struct command_scope *command) {
    int64_t code = command->unwind.exception;
    guest_unwind_abandon(&command->unwind);
    guest_unwind_handled(&command->unwind, code);
    printf("zc: uncaught guest exception 0x%016lx\n", (unsigned long)code);
    return -1;
}
static void command_failed(struct command_scope *command) {
    /* zc_fail returns to task zero before longjmp. This setjmp may belong to
     * a non-root task (for example the graphical terminal), whose stack is
     * where execution resumes. Restore its context before touching its
     * unwind chain or returning to its caller. */
    if (command->owner) {
        unsigned owner_index = (unsigned)(command->owner - guest_fibers);
        if (owner_index < GUEST_TASKS) {
            guest_current = owner_index;
            Fs = owner_index ? command->owner->words : &task;
            set_guest_task(command->owner->words);
        }
        command->owner->unwind = command->unwind.previous;
    }
    guarded = 0;
}
int zc_exec(const char *src) {
    if (compiler_recovery_active) {
        zc_output("zc: source compilation during parsing is unsupported\n");
        return -1;
    }
    if (!ready || failed) {
        zc_output("zc: session unavailable; use zreset\n");
        return -1;
    }
    struct command_scope command;
    jmp_buf landing;
    command_enter(&command, &landing);
    if (command.owner && setjmp(landing))
        return command_exception(&command);
    guarded = 1;
    if (setjmp(guard)) {
        command_failed(&command);
        return -1;
    }
    if (key_reset)
        key_reset();
    /* The bootstrap can compile before KernelA/KernelB bind a guest CTask.
     * Once bound, interactive zc input follows ExeCmdLine's per-statement
     * answer path. Module loads keep their separate load-only path. */
    int compile_error = 0;
    (void)execute_source_mode("<shell>", src, guest_task_bound, guest_task_bound,
                              NULL, 0x001 | 0x002 | 0x004, 0, 1, &compile_error);
    command_leave(&command);
    return compile_error ? -1 : 0;
}
static int zc_load_mode(const char *path, int recover) {
    if (compiler_recovery_active) {
        zc_output("zc: source compilation during parsing is unsupported\n");
        return -1;
    }
    char resolved[134];
    int relative = path && path[0] != '/' && strncmp(path, "disk:", 5);
    if (!ready || failed) {
        zc_output("zc: session unavailable; use zreset\n");
        return -1;
    }
    struct command_scope command;
    jmp_buf landing;
    command_enter(&command, &landing);
    if (command.owner && setjmp(landing))
        return command_exception(&command);
    guarded = 1;
    if (setjmp(guard)) {
        command_failed(&command);
        return -1;
    }
    if (relative) {
        if (guest_path(path, resolved)) {
            command_leave(&command);
            zc_output("zc: invalid source path\n");
            return -1;
        }
        path = resolved;
    }
    /* Canonical boot/module paths retain their pinned archive semantics;
     * relative application loads use the same merged view as FileRead. */
    int r = load_source_path(path, relative, recover);
    command_leave(&command);
    return r;
}
int zc_load(const char *path) {
    return zc_load_mode(path, 1);
}
int zc_call(const char *name, int64_t *out) {
    if (!ready || failed)
        return -1;
    CHashFun *f = (CHashFun *)HashFind((char *)name, Fs->hash_table, HTT_FUN, 1);
    if (!f || f->argc || !f->fun_ptr || (f->base.base.type & HTF_EXTERN)) {
        printf("zc: no zero-argument function %s\n", name);
        return -1;
    }
    if (!f->return_class || f->return_class->raw_type < RT_I8i ||
        f->return_class->raw_type > RT_U64i) {
        zc_output("zc: zcall requires an integer return type\n");
        return -1;
    }
    struct command_scope command;
    jmp_buf landing;
    command_enter(&command, &landing);
    if (command.owner && setjmp(landing))
        return command_exception(&command);
    guarded = 1;
    if (setjmp(guard)) {
        command_failed(&command);
        return -1;
    }
    if (guest_task_bound && !guest_fibers[guest_current].source_context)
        (void)guest_prompt_context();
    if (key_reset)
        key_reset();
    int64_t r = FFI_CALL_TOS_0(f->fun_ptr);
    if (out)
        *out = r;
    command_leave(&command);
    return 0;
}
void zc_idle_step(void) {
    if (!ready || failed || !guest_task_bound || guest_current ||
        guest_task_exe_active)
        return;
    guarded = 1;
    if (setjmp(guard)) {
        guest_background_dispatch = 0;
        zeal_fb_task_frame_cancel();
        guarded = 0;
        return;
    }
    unsigned next = next_guest(0);
    if (guest_focus_task || next) {
        guest_background_dispatch = 1;
        (void)host_task_yield(NULL);
        guest_background_dispatch = 0;
    }
    // The interactive shell sleeps about 1 ms between polls. Refreshing each
    // 16 idle steps gives ZealC window controls an input/render loop without
    // consuming one of the guest's limited cooperative task slots.
    if (++guest_idle_frame_divider >= 16) {
        guest_idle_frame_divider = 0;
        if (!guest_winmgr_tick_fun) {
            guest_winmgr_tick_fun = (CHashFun *)HashFind(
                "BootstrapWinMgrTick", Fs->hash_table, HTT_FUN, 1);
        }
        /* The bootstrap shell writes directly to scanout. Keep the upstream
         * manager's empty background from replacing it unless an app window
         * or the diagnostic demo is active. */
        if ((window_demo_loaded || gui_terminal_active) &&
            guest_winmgr_tick_fun && guest_winmgr_tick_fun->fun_ptr &&
            !guest_winmgr_tick_fun->argc &&
            !(guest_winmgr_tick_fun->base.base.type & HTF_EXTERN)) {
            (void)guest_task_frame_run();
        }
    }
    guarded = 0;
}
int zc_focus_owns_input(void) {
    return ready && !failed && guest_task_bound &&
           guest_focus_task != guest_fibers[0].words &&
           valid_guest_task(guest_focus_task);
}
static int64_t host_virtio_net_ready(int64_t *a) {
    (void)a;
    return zc_virtio_net_ready();
}

static int64_t host_virtio_net_mac(int64_t *a) {
    return zc_virtio_net_mac((uint8_t *)(uintptr_t)a[0]);
}

static int64_t host_virtio_net_send(int64_t *a) {
    if (a[1] < 0 || (uint64_t)a[1] > UINT32_MAX) return -1;
    return zc_virtio_net_send((const void *)(uintptr_t)a[0], (uint32_t)a[1]);
}

static int64_t host_virtio_net_recv(int64_t *a) {
    if (a[1] < 0 || (uint64_t)a[1] > UINT32_MAX) return -1;
    return zc_virtio_net_recv((void *)(uintptr_t)a[0], (uint32_t)a[1]);
}

void zc_init(const void *archive, size_t size, zc_output_fn output) {
    /* Opt-in timer experiments do not survive compiler/session resets. */
    zc_sound_timer_disable();
    zc_ram_clear();
    if (archive) {
        source_archive = archive;
        archive_size = size;
    }
    if (output) {
        output_cb = output;
        output_cb_faulted = 0;
    }
    ready = failed = loaded_modules = 0;
    window_demo_loaded = 0;
    window_demo_restore_gui_terminal = 0;
    gui_terminal_active = 0;
    guest_keydev_put_key = NULL;
    memset(guest_ctrl_alt_cbs, 0, sizeof(guest_ctrl_alt_cbs));
    guest_ctrl_alt_break_requested = 0;
    memset(guest_ctrl_alt_no_shift_descs, 0,
           sizeof(guest_ctrl_alt_no_shift_descs));
    memset(guest_ctrl_alt_shift_descs, 0,
           sizeof(guest_ctrl_alt_shift_descs));
    guest_doc_recalc_stub = NULL;
    guest_home_dir_ptr = NULL;
    gui_terminal_modules_loaded = 0;
    /* A lexer exception can longjmp out of #assert while the Aiwnios parser
     * depth counters are nonzero. zreset starts a new compiler session, so
     * discard that abandoned parse state before loading the bootstrap again. */
    aiwnios_switch_depth = 0;
    aiwnios_fun_depth = 0;
    compiler_recovery_active = 0;
    compiler_recovery_errors = 0;
    guest_task_bound = 0;
    /* zreset rebuilds both allocator arenas while native platform mirrors
     * outlive the old guest heap. Never reuse the previous CCPU allocation or
     * its cached size: the address can be recycled for an unrelated small
     * allocation before KernelB is included again. */
    guest_cpu_structs = NULL;
    guest_cpu_struct_size = 0;
    source_winmgr_active = 0;
    guest_current = guest_completed = 0;
    guest_job_count = 0;
    memset(guest_tracked_jobs, 0, sizeof(guest_tracked_jobs));
    guest_task_exe_active = 0;
    guest_job_call_active = 0;
    guest_background_dispatch = 0;
    guest_idle_frame_divider = 0;
    guest_task_frame_count = 0;
    guest_mesh_overlay_calls = 0;
    guest_mesh_overlay_gate_skips = 0;
    guest_mesh_overlay_resource_skips = 0;
    guest_mesh_overlay_range_skips = 0;
    guest_mesh_overlay_applied_frames = 0;
    guest_mesh_overlay_pixels = 0;
    guest_mesh_overlay_rgba_frames = 0;
    guest_mesh_overlay_indexed_frames = 0;
    guest_mesh_overlay_sample_index = SIZE_MAX;
    guest_mesh_overlay_sample_rgba = 0;
    guest_mesh_overlay_sample_scanout = 0;
    memset(guest_mesh_previous_mask, 0, sizeof(guest_mesh_previous_mask));
    memset(guest_mesh_previous_owner, 0, sizeof(guest_mesh_previous_owner));
    memset(guest_mesh_retired_mask, 0, sizeof(guest_mesh_retired_mask));
    guest_mesh_retired_pixels = guest_mesh_retired_pending = 0;
    guest_keyboard_route_polls = 0;
    guest_keyboard_route_reads = 0;
    guest_keyboard_route_posts = 0;
    guest_keyboard_route_drops = 0;
    guest_keyboard_focus_changes_during_poll = 0;
    guest_keyboard_focus_change_first_old = -1;
    guest_keyboard_focus_change_first_new = -1;
    guest_keyboard_focus_change_last_old = -1;
    guest_keyboard_focus_change_last_new = -1;
    guest_keyboard_focus_last_polled = NULL;
    guest_key_route_trace_count = 0;
    guest_focus_next_calls = 0;
    guest_focus_next_old = guest_focus_next_new = -1;
    guest_focus_invalid_resets = 0;
    guest_focus_invalid_task = -1;
    guest_focus_cancel_restores = 0;
    guest_focus_cancel_master = -1;
    guest_keyboard_route_last_type = 0;
    guest_keyboard_route_last_arg1 = 0;
    guest_keyboard_route_last_arg2 = 0;
    memset(guest_message_scan_key_hits, 0, sizeof(guest_message_scan_key_hits));
    guest_message_scan_last_consumer = -1;
    guest_message_scan_last_code = 0;
    guest_message_scan_last_arg1 = 0;
    guest_message_scan_last_arg2 = 0;
    guest_message_scan_last_task = -1;
    guest_keyboard_route_last_target = -1;
    guest_keyboard_route_final_target = -1;
    guest_xcal_key_dequeues = 0;
    guest_xcal_key_deletes = 0;
    guest_xcal_last_dequeue_code = 0;
    guest_xcal_last_dequeue_ch = 0;
    guest_xcal_last_dequeue_scan = 0;
    guest_xcal_last_dequeue_task = -1;
    guest_xcal_message_scans = 0;
    guest_xcal_last_scan_task = -1;
    guest_xcal_scans_with_pending = 0;
    guest_xcal_last_pending_code = 0;
    guest_xcal_focus_posts = 0;
    guest_xcal_last_focus_post_type = 0;
    guest_xcal_last_focus_post_scan = 0;
    guest_xcal_frame_trace_budget = 0;
    guest_xcal_frame_trace_count = 0;
    guest_xcal_ode_trace_budget = 0;
    guest_xcal_yield_trace_budget = 0;
    guest_keyboard_last_final_target = -1;
    guest_keyboard_last_final_target_flags = 0;
    guest_winmgr_tick_fun = NULL;
    guest_focus_task = NULL;
    /* The shared text object can point into the session's staging buffers.
     * Drop those addresses before reclaiming/reusing the compiler arenas. */
    memset(guest_text_globals, 0, sizeof(guest_text_globals));
    /* KernelB allocates these accounting mirrors in the compiler arena.
     * The arena is about to be reinitialized, so they must not be written
     * again until KernelB has allocated fresh mirrors for this session. */
    guest_sys_data_bp = guest_sys_code_bp = NULL;
    guest_pool_alloced_off = guest_pool_used_off = SIZE_MAX;
    memset(guest_fibers, 0, sizeof(guest_fibers));
    set_guest_task(NULL);
    memset(&task, 0, sizeof(task));
    memset(&data_heap, 0, sizeof(data_heap));
    memset(&code_heap, 0, sizeof(code_heap));
    memset(&guest_stack_heap, 0, sizeof(guest_stack_heap));
    memset(files, 0, sizeof(files));
    /* The archive survives zreset, but its index is allocated in the arena
     * being reinitialized. Rebuild the index on the first source lookup. */
    source_archive_index = NULL;
    source_archive_index_count = 0;
    source_archive_index_state = 0;
    arena_init(0, data_arena, sizeof(data_arena));
    arena_init(1, code_arena, sizeof(code_arena));
    Fs = &task;
    task.heap = &data_heap;
    task.code_heap = &code_heap;
    code_heap.is_code_heap = 1;
    guarded = 1;
    if (setjmp(guard)) {
        guarded = 0;
        return;
    }
    task.hash_table = HashTableNew(1024, NULL);
    /* Bootstrap.ZC defines tS() in terms of this host monotonic clock. Bind it
     * before compiling Bootstrap so its zero-argument callsite resolves. */
    PrsBindCSymbol("ZcMonotonicNs", host_monotonic_ns, 0);
    /* Stock StartOS includes its headers directly instead of loading them
     * through load_source_path. Publish these functions before their extern
     * declarations enter the compiler so those nested declarations resolve. */
    PrsBindCSymbol("Cd", host_cd, 2);
    PrsBindCSymbol("DirCur", host_dir_cur, 2);
    if (load_inner("/System/Bootstrap.ZC")) {
        guarded = 0;
        return;
    }
    pow10_values[309] = 1.0;
    for (int i = 1; i <= 308; i++) {
        pow10_values[309 + i] = pow10_values[308 + i] * 10.0;
        pow10_values[309 - i] = pow10_values[310 - i] / 10.0;
    }
    PrsBindCSymbol("pow10_I64", &pow10_I64_host, 0);
    const struct {
        const char *name;
        int64_t (*fn)(int64_t *);
        int arity;
    } bindings[] = {{"ZcSoundMaxPumpGapUs", host_sound_max_pump_gap, 0},
                    {"ZcRawDiskSectors", host_raw_disk_sectors, 0},
                    {"ZcRawDiskRead", host_raw_disk_read, 3},
                    {"ZcRawDiskWrite", host_raw_disk_write, 3},
                    {"ZcRawRedSeaGeometry", host_raw_redsea_geometry, 2},
                    {"ZcSoundSubmittedFrames", host_sound_submitted_frames, 0},
                    {"ZcSoundTimerEnable", host_sound_timer_enable, 0},
                    {"ZcSoundTimerIrqCount", host_sound_timer_irqs, 0},
                    {"ZcSoundTimerTotalIrqs", host_sound_timer_total_irqs, 0},
                    {"ZcVkIrqCount", host_vk_irq_count, 0},
                    {"ZcVkIrqChords", host_vk_irq_chords, 0},
                    {"ZcCtrlAltBreakQueued", host_ctrl_alt_break_queued, 0},
                    {"ZcSoundTimerEnabled", host_sound_timer_enabled, 0},
                    {"ZcSoundCurrentHz", host_sound_current_hz, 0},
                    {"ZcVirtioNetReady", host_virtio_net_ready, 0},
                    {"ZcVirtioNetGetMac", host_virtio_net_mac, 1},
                    {"ZcVirtioNetSend", host_virtio_net_send, 2},
                    {"ZcVirtioNetRecv", host_virtio_net_recv, 2},
                    {"MAlloc", host_malloc, 2}, {"CAlloc", host_calloc, 2},
                    {"MAllocAligned", host_malloc_aligned, 4},
                    {"CAllocAligned", host_calloc_aligned, 4},
                    {"ZcSystemTask", host_system_task, 0},
                    {"Call", host_call, 1},
                    {"ZcCallExtStr", host_call_ext_str_zero, 1},
                    {"Option", host_option, 2},
                    {"OptionGet", host_option_get, 1},
                    {"ZcTaskValidate", host_task_validate, 1},
                    {"ZcTaskKill", host_kill, 3},
                    {"ZcSpawn", host_spawn, 7},
                    {"Free", host_free, 1},  {"MSize", host_msize, 1},
                    {"ZcManagedAllocationSize", host_managed_allocation_size, 1},
                    /* MSize2 is ZealOS internal size; alias requested size for now. */
                    {"MSize2", host_msize, 1},
                    {"MemCopy", host_copy, 3},  {"MemSet", host_set, 3}, {"SwapI64", host_swap, 2},
                    {"SwapU8", host_swap_u8, 2}, {"SwapU32", host_swap_u32, 2},
                    {"StrNICompare", host_str_nicompare, 3},
                    {"StrCopy", host_str_copy, 2},
                    {"StrIMatch", host_str_imatch, 2},
                    {"DCBlotColor4", host_dc_blot_color4, 4},
                    {"GrRopEquU8NoClipping", host_gr_rop_equ_u8_no_clipping, 3},
                    {"ZcGrRopEquU8NoClipping", host_gr_rop_equ_u8_with_font, 4},
                    {"Puts", host_puts, 1},
                    {"ZcTaskSpawn", host_task_spawn, 1},
                    {"ZcCallNOnStack", host_call_n_on_stack, 5},
                    {"ZcTaskYield", host_task_yield, 0}, {"ZcTaskRun", host_task_run, 0},
                    {"ZcTaskResult", host_task_result, 1},
                    {"ZcTaskFrameRun", host_task_frame_run, 0},
                    {"ZcMouseStateUpdate", host_mouse_state_update, 5},
                    {"ZcMouseButtonsUpdate", host_mouse_buttons_update, 2},
                    {"ZcFbTextSpan", host_fb_text_span, 10},
                    {"ZcFbTextCellsDrawn", host_fb_text_cells_drawn, 0},
                    {"ZcFbTextPixel", host_fb_text_pixel, 2},
                    {"ZcFbTextChar", host_fb_text_char, 8},
                    {"ZcFbTextFill", host_fb_text_fill, 8},
                    {"ZcFbTextRect", host_fb_text_rect, 7},
                    {"ZcFbTextFlush", host_fb_text_flush, 3},
                    {"ZcDocUpdateTaskDocs", host_doc_update_task_docs, 1},
                    {"ZcDocRecalc", host_doc_recalc, 2},
                    {"ZcActiveGrGlobals", host_active_gr_globals, 0},
                    {"ZcActiveMouseGlobals", host_active_mouse_globals, 0},
                    {"ZcActiveMouseHardGlobals",
                     host_active_mouse_hard_globals, 0},
                    {"ZcActiveWinMgrGlobals", host_active_winmgr_globals, 0},
                    {"ZcSetWinMgrTask", host_set_winmgr_task, 1},
                    {"ZcFbTextFlushRect", host_fb_text_flush_rect, 6},
                    {"ZcFbGraphPlot", host_fb_graph_plot, 8},
                    {"ZcFbGraphColor", host_fb_graph_color, 1},
                    {"ZcFbGraphPaletteSet", host_fb_graph_palette_set, 1},
                    {"ZcFbSetWinZBuffer", host_fb_set_win_z_buffer, 1},
                    {"ZcFbSetWinPixelZBuffer",
                     host_fb_set_win_pixel_z_buffer, 1},
                    {"ZcFbGraphRect", host_fb_graph_rect, 10},
                    {"ZcFbGraphText", host_fb_graph_text, 9},
                    {"ZcFbGraphLine", host_fb_graph_line, 12},
                    {"ZcFbScreenWidth", host_fb_screen_width, 0},
                    {"ZcFbScreenHeight", host_fb_screen_height, 0},
                    {"ZcFbTaskTextCompose", host_fb_task_text_compose, 5},
                    {"ZcFbShellTextCompose", host_fb_shell_text_compose, 2},
                    {"ExePrint", host_exe_print, 3},
                    {"ExePrint2", host_exe_print2, 3}};
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); i++)
        PrsBindCSymbol((char *)bindings[i].name, (void *)bindings[i].fn, bindings[i].arity);
    __clear_cache(code_arena, code_arena + sizeof(code_arena));
    ready = 1;
    guarded = 0;
    zc_output("zc: native compiler ready (persistent session)\n");
}
int zc_start_graphics(void) {
    static const char *const modules[] = {
        "/Kernel/KernelA.HH",
        "/Kernel/KernelB.HH",
        "/Kernel/KernelC.HH",
        /* Kernel.PRJ loads SerialDev/Keyboard before StartOS. The extracted
         * portable helpers provide that compiler context without importing
         * PS/2 I/O, and must precede Menu/MakeSystem users. */
        "/System/KeyboardBridge.ZC",
        "/Kernel/KMathB.ZC",
        "/Kernel/QueueBridge.ZC",
        "/System/TaskBridge.ZC",
        "/System/Externs.ZC",
        "/System/SoundEffects.ZC",
        /* Make the stock ZealOS structure inspector and debugger helpers
         * available to apps and demos, just as MakeSystem loads Debug.ZC. */
        "/System/Debug.ZC",
        /* GrUpdateTaskODEs is part of the normal source frame path. Load its
         * implementation during boot so task-owned ODEs advance without an
         * application having to load MathODE.ZC manually. */
        "/System/Math/MathODE.ZC",
        "/System/Gr/GrInitA.ZC",
        "/System/Gr/Gr.HH",
        "/System/Gr/SpriteBridge.ZC",
        "/System/Gr/GrExterns.ZC",
        "/System/Gr/GrGlobals.ZC",
        "/System/Gr/GrPalette.ZC",
        "/System/Gr/GrDC.ZC",
        "/System/Gr/GrBitMap.ZC",
        "/System/Gr/GrBlot3.ZC",
        "/System/Gr/GrMath.ZC",
        "/System/Math/PolarBridge.ZC",
        "/System/Gr/GrPrimatives.ZC",
        "/System/Menu.ZC",
        "/System/Win.ZC",
        "/System/WinMgr.ZC",
        "/System/Gr/WinMgrBoot.ZC",
        "/System/Gr/GrScreen.ZC",
        "/System/Gr/GrBootBridge.ZC",
        /* The boot terminal exposes the source three-axis view control in
         * its OS menu, so load it after the task and graphics primitives. */
        "/System/Ctrls/ViewAngles.ZC",
        /* Span and Strut use ZealOS's standard stateful button controls. */
        "/System/Ctrls/CtrlsBttn.ZC",
        /* Stock reporting utilities depend on these common system modules.
         * Load their real implementations into the desktop namespace. */
        "/System/Memory.ZC",
        "/System/BlkDev/DiskCheck.ZC",
        "/System/BlkDev/Touch.ZC",
    };
    const unsigned char *archive = source_archive;
    size_t archive_len = archive_size;
    zc_output_fn output = output_cb;
    CHashGlblVar *winmgr_task;
    CHashGlblVar *system_task;

    /* KernelA/B bind the guest CTask model while these modules load, so the
     * bootstrap session is expected to enter here before guest_task_bound. */
    if (!ready || failed)
        return -1;
    zc_output("zc: loading upstream ZealOS graphics sources\n");
    guarded = 1;
    if (setjmp(guard)) {
        guarded = 0;
        zc_output("zc: upstream graphics source load failed; returning to bootstrap shell\n");
        zc_init(archive, archive_len, output);
        return -1;
    }
    for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); i++) {
        if (load_inner(modules[i])) {
            guarded = 0;
            zc_output("zc: upstream graphics source missing; returning to bootstrap shell\n");
            zc_init(archive, archive_len, output);
            return -1;
        }
    }
    /* SpriteRaster loaded with the early bridge; bind text borders to the
     * source GrLine once the desktop graphics primitives are available. */
    execute_source("<sprite text line binding>",
                   "BootstrapSpriteTextLineSet(&GrLine);");
    /* GrInit's normal startup selects a palette before applications can save
     * it. The incremental source boot must do that too, rather than relying
     * on the fallback presenter's lazy initialization of an all-zero palette. */
    execute_source("<graphics startup>", "PaletteSetSlate(FALSE);");
    /* Verify the source ODE pipeline in the same compiler hash that loaded
     * the modules. Later shell calls may run with a task-local Fs/hash table. */
    const char *const ode_symbols[] = {
        "ODENew", "ODEsUpdate", "GrUpdateTaskODEs"
    };
    for (size_t i = 0; i < sizeof(ode_symbols) / sizeof(*ode_symbols); i++) {
        CHashFun *fun = (CHashFun *)HashFind((char *)ode_symbols[i],
                                             Fs->hash_table, HTT_FUN, 1);
        if (!fun || !fun->fun_ptr || (fun->base.base.type & HTF_EXTERN)) {
            guarded = 0;
            zc_output("zc: boot graphics ODE hook missing; returning to bootstrap shell\n");
            zc_init(archive, archive_len, output);
            return -1;
        }
    }
    zc_output("zc: boot graphics ODE hooks ready\n");
    winmgr_task = (CHashGlblVar *)HashFind("sys_winmgr_task", Fs->hash_table,
                                           HTT_GLBL_VAR, 1);
    system_task = (CHashGlblVar *)HashFind("sys_task", Fs->hash_table,
                                           HTT_GLBL_VAR, 1);
    if (!winmgr_task || !winmgr_task->data_addr ||
        !system_task || !system_task->data_addr ||
        !*(void **)system_task->data_addr) {
        guarded = 0;
        zc_output("zc: upstream graphics task root unavailable; returning to bootstrap shell\n");
        zc_init(archive, archive_len, output);
        return -1;
    }
    /* WinMgrTask is not spawned yet. Give its unchanged renderer the existing
     * shell task ring until the real WinMgr task lifecycle is brought up. */
    if (!*(void **)winmgr_task->data_addr)
        *(void **)winmgr_task->data_addr = *(void **)system_task->data_addr;
    guarded = 0;
    zc_output("zc: upstream ZealOS graphics sources loaded\n");
    return 0;
}
int zc_start_winmgr(void) {
    int64_t result = 0;
    if (!ready || failed ||
        zc_call("BootstrapGrContextFlagsInit", &result) != 0 ||
        result != 0x2a)
        return -1;
    result = 0;
    if (!ready || failed || zc_call("BootstrapWinMgrStart", &result) != 0)
        return -1;
    if (result != 0x2a)
        return -1;
    source_winmgr_active = 1;
    return 0;
}
int zc_start_gui_terminal(void) {
    static const char *const modules[] = {
        "/Kernel/SerialDev/Message.ZC",
        "/Kernel/Job.ZC",
        "/Kernel/KeyDev.ZC",
        "/System/DolDoc/DocBin.ZC",
        "/System/DolDoc/DocNew.ZC",
        "/System/DolDoc/DocPutKey.ZC",
        "/System/DolDoc/DocPutS.ZC",
        "/System/DolDoc/DocDblBuf.ZC",
        "/System/DolDoc/DocTerm.ZC",
    };
    static const char *const doc_modules[] = {
        "/System/DolDoc/DocInit.ZC",
        "/System/DolDoc/DocPlain.ZC",
        "/System/DolDoc/DocRecalcLib.ZC",
        "/System/DolDoc/DocHighlight.ZC",
        "/System/DolDoc/DocRecalc.ZC",
        /* DocPutS was first compiled to break DolDoc's load cycle. Recompile
         * after DocPlain defines ParseDollarCmd so DocLoad/DocPrint retain the
         * real parser, including welcome text, links, colors and saved flags. */
        "/System/DolDoc/DocPutS.ZC",
        /* SpriteBridge was compiled during graphics startup against the
         * cycle-breaking DocPutS/parser. Rebind DocSprite/Sprite now that the
         * real DolDoc parser is loaded, so embedded CSprites become DOCT_SPRITE
         * entries instead of inert DOCT_ERROR entries. */
        "/System/Gr/SpriteBridge.ZC",
        /* DocClear was compiled against the early no-op DocPrint. Rebind its
         * original body after the real writer exists, before applications and
         * editor helpers capture its address. */
        "/System/DolDoc/DocRecalcLib.ZC",
        /* Make the pinned document/file/editor stack available to the normal
         * graphical shell instead of leaving Ed as a source-load-only path. */
        "/System/DolDoc/DocFile.ZC",
        /* Debug's initial load precedes the full DolDoc parser. Rebind the
         * report renderer now that DocPrint and tree commands are available. */
        "/System/Debug.ZC",
        "/System/DolDoc/DocRun.ZC",
        "/System/DolDoc/DocForm.ZC",
        /* DocTop must select the first real form field, rather than the
         * cycle-breaking DocFormFwd stub captured during the early load. */
        "/System/DolDoc/DocRecalcLib.ZC",
        "/System/DolDoc/DocGet.ZC",
        "/System/DolDoc/DocChar.ZC",
        "/System/DolDoc/DocFind.ZC",
        "/System/DolDoc/DocLink.ZC",
        "/System/DolDoc/DocEd.ZC",
        /* DocFileEd was compiled while DocEd was a cycle-breaking stub.
         * Rebind the link layer after the real editor exists, then Ed after
         * the link layer, so stock Ed("file") opens an interactive document. */
        "/System/DolDoc/DocLink.ZC",
        "/System/DolDoc/DocEd.ZC",
        /* DocMenu was compiled against the cycle-breaking DocEd stub.
         * Rebind chooser entry points to the real interactive editor before
         * PopUpOk, color pickers and applications capture their addresses. */
        "/System/DolDoc/DocForm.ZC",
        "/System/DolDoc/DocPopUp.ZC",
        "/System/DolDoc/ColorPicker.ZC",
        "/System/DolDoc/DocClipBoard.ZC",
        /* These loaders use DocGoToLine and the initialized document stack. */
        "/System/MapFile.ZC",
        "/System/God/BibleCompat.ZC",
        /* Rebind the terminal's RIGHT_AINCLUDE action to real SysFile. */
        "/System/DolDoc/DocTerm.ZC",
        "/System/TaskSettings.ZC",
        "/System/ServerTask.ZC",
        "/System/UserTask.ZC",
        /* Bind CtrlAltT to the original User body instead of the early stub.
         * KeyDevInit is performed once on root's persistent stack below. */
        "/Kernel/KeyDev.ZC",
        "/System/SourceDir.ZC",
        /* Native FileMgr uses the merged source-volume CDirEntry adapter. */
        "/System/BlkDev/FileMgr.ZC",
        "/System/SourceHome.ZC",
        "/System/VersionScalars.ZC",
        "/System/StringUtilities.ZC",
        "/System/DateBridge.ZC",
        "/Kernel/QuickSort.ZC",
        "/System/DolDoc/DocCompiler.ZC",
        "/System/DolDoc/DocTree.ZC",
        "/System/Registry.ZC",
        "/System/SourceRegistry.ZC",
        /* The normal key handler calls these services; load their upstream
         * implementations before rebinding DocPutKey below. */
        "/System/AutoComplete/ACFill.ZC",
        "/System/AutoComplete/ACTask.ZC",
        "/System/AutoComplete/ACInit.ZC",
        /* Direct calls retain the function present at compile time. The
         * first DocPutKey load breaks DolDoc's dependency cycle, but binds
         * EdCharIns/EdCursorLeft/etc. to bootstrap stand-ins. Recompile after
         * their real definitions exist, before installing KDDocPutKey. */
        "/System/DolDoc/DocPutKey.ZC",
        /* DocPrintPartial calls DocPutKey directly. Recompile it after the
         * final key handler, otherwise partial dollar directives still use
         * the cycle-breaking editor and render as text instead of buttons. */
        "/System/DolDoc/DocPutS.ZC",
        "/System/SourcePrompt.ZC",
        "/System/SourceTraining.ZC",
        "/System/HomeStartUp.ZC",
        "/System/GuiTerminal.ZC",
    };
    int64_t result = 0;
    if (!ready || failed || gui_terminal_active || !zc_source_winmgr_active())
        return gui_terminal_active ? 0 : -1;
    if (!gui_terminal_modules_loaded) {
        for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); i++)
            if (zc_load_mode(modules[i], 0) != 0)
                return -1;
        if (zc_call("BootstrapDefinesLoad", &result) != 0)
            return -1;
        for (size_t i = 0; i < sizeof(doc_modules) / sizeof(*doc_modules); i++) {
            if (zc_load_mode(doc_modules[i], 0) != 0)
                return -1;
            /* DocInit is a function, not a top-level module initializer. The
             * bridge parser only knows the early bootstrap commands until its
             * real command/flag tables are populated. */
            if (!strcmp(doc_modules[i], "/System/DolDoc/DocInit.ZC") &&
                    zc_exec("DocInit;") != 0)
                return -1;
        }
        gui_terminal_modules_loaded = 1;
    }
    zc_output("zc: graphical terminal starting system task\n");
    if (zc_call("BootstrapSystemTaskStart", &result) != 0 || result != 42)
        return -1;
    zc_output("zc: graphical terminal starting registry\n");
    if (zc_call("BootstrapRegistryStart", &result) != 0 || result != 42)
        return -1;
    zc_output("zc: graphical terminal initializing devices\n");
    if (zc_call("BootstrapGuiTerminalDevicesInit", &result) != 0 || result != 42)
        return -1;
    result = 0;
    zc_output("zc: graphical terminal spawning task\n");
    if (zc_call("BootstrapGuiTerminalStart", &result) != 0 || result != 0x2a)
        return -1;
    zc_output("zc: graphical terminal task spawned\n");
    /* BootstrapGuiTerminalStart assigns VM keyboard focus to the visible
     * graphical shell. The serial shell remains available through UART. */
    gui_terminal_active = 1;
    return 0;
}
int zc_start_home_startup(void) {
    int64_t result = 0;
    if (!ready || failed || !gui_terminal_active || !source_winmgr_active)
        return -1;
    result = 0;
    if (zc_call("BootstrapGuiTerminalHomeStart", &result) != 0 || result != 0x2a)
        return -1;
    return 0;
}
int zc_stop_gui_terminal(void) {
    int64_t result = 0;
    if (!ready || failed || !gui_terminal_active ||
        zc_call("BootstrapGuiTerminalStop", &result) != 0 || result != 0x2a)
        return -1;
    gui_terminal_active = 0;
    guest_focus_task = NULL;
    return 0;
}
int zc_gui_terminal_active(void) {
    return gui_terminal_active;
}
int zc_stop_winmgr(void) {
    int64_t result = 0;
    if (!ready || failed)
        return -1;
    /* A native-only session has no source graphics modules to call into.
     * Reset the source-manager flag with each session, and make stop
     * idempotent so later zreset commands do not look up an absent hook. */
    if (!source_winmgr_active)
        return 0;
    if (zc_call("BootstrapWinMgrStop", &result) != 0)
        return -1;
    if (result != 0x2a)
        return -1;
    source_winmgr_active = 0;
    return 0;
}
int zc_source_winmgr_active(void) {
    return ready && !failed && source_winmgr_active;
}
static int zc_window_demo_restore_terminal(void) {
    if (!window_demo_restore_gui_terminal)
        return 0;
    window_demo_restore_gui_terminal = 0;
    int64_t result = 0;
    if (zc_call("BootstrapGuiTerminalShow", &result) != 0 || result != 0x2a) {
        zc_output("windowdemo: graphical terminal could not be shown; type gtermstop then gterm to retry\n");
        return -1;
    }
    return 0;
}
int zc_start_window_demo(void) {
    int64_t result = 0;
    if (!ready || failed)
        return -1;
    if (window_demo_loaded) {
        zc_output("windowdemo: already loaded; stop it before restarting\n");
        return -1;
    }
    if (gui_terminal_active) {
        if (zc_call("BootstrapGuiTerminalHide", &result) != 0 || result != 0x2a)
            return -1;
        window_demo_restore_gui_terminal = 1;
    }
    if (zc_stop_winmgr() != 0) {
        zc_output("windowdemo: could not stop the source window manager\n");
        (void)zc_window_demo_restore_terminal();
        return -1;
    }
    if (zc_call("BootstrapFrameUseBridge", &result) != 0 || result != 0x2a) {
        zc_output("windowdemo: could not select the framebuffer bridge\n");
        (void)zc_start_winmgr();
        (void)zc_window_demo_restore_terminal();
        return -1;
    }
    if (zc_load("/Tests/WindowDragLive.ZC") != 0) {
        (void)zc_call("BootstrapFrameUseSource", NULL);
        zc_output("windowdemo: could not load the WindowDragLive fixture\n");
        (void)zc_start_winmgr();
        (void)zc_window_demo_restore_terminal();
        return -1;
    }
    window_demo_loaded = 1;
    if (zc_call("WindowDragLiveStart", &result) != 0 || result != 0x2a) {
        (void)zc_call("WindowDragLiveStop", NULL);
        (void)zc_call("BootstrapFrameUseSource", NULL);
        window_demo_loaded = 0;
        zc_output("windowdemo: WindowDragLiveStart failed\n");
        (void)zc_start_winmgr();
        (void)zc_window_demo_restore_terminal();
        return -1;
    }
    if (zc_start_winmgr() != 0) {
        (void)zc_call("WindowDragLiveStop", NULL);
        (void)zc_call("BootstrapFrameUseSource", NULL);
        window_demo_loaded = 0;
        zc_output("windowdemo: source window manager restart failed; fixture stopped\n");
        (void)zc_start_winmgr();
        (void)zc_window_demo_restore_terminal();
        return -1;
    }
    return 0;
}
int zc_stop_window_demo(void) {
    if (!window_demo_loaded)
        return 0;
    /* Stop the periodic source renderer before tearing down its task windows. */
    int failed_stop = zc_stop_winmgr() != 0;
    if (zc_call("WindowDragLiveStop", NULL) != 0)
        failed_stop = 1;
    if (zc_call("BootstrapFrameUseSource", NULL) != 0)
        failed_stop = 1;
    if (zc_start_winmgr() != 0)
        failed_stop = 1;
    window_demo_loaded = 0;
    if (zc_window_demo_restore_terminal() != 0)
        failed_stop = 1;
    return failed_stop ? -1 : 0;
}
int zc_window_demo_active(void) {
    return window_demo_loaded;
}
int zc_reset_session(void) {
    if (ready && !failed) {
        if (window_demo_loaded) {
            // Do not recreate a terminal task while the compiler session is
            // being torn down below.
            window_demo_restore_gui_terminal = 0;
            if (zc_stop_window_demo() != 0)
                return -1;
        }
        if (gui_terminal_active && zc_stop_gui_terminal() != 0)
            return -1;
        if (zc_stop_winmgr() != 0)
            return -1;
    }
    zc_init(NULL, 0, NULL);
    return ready && !failed ? 0 : -1;
}
void zc_status(void) {
    size_t used[2] = {0}, blocks[2] = {0};
    size_t dead_task_bytes = 0, dead_task_blocks = 0;
    int64_t gui_terminal_window = 0;
    int64_t gui_key_events = 0, gui_last_char = 0, gui_last_scan = 0;
    int64_t gui_editor_active = 0;
    int64_t gui_editor_raw = -1;
    struct guest_fiber *keyboard_focus = ready
        ? find_guest_task(guest_focus_task) : NULL;
    uint64_t scanout_nonblack = zeal_fb_nonblack_pixels();
    for (unsigned a = 0; a < 2; a++)
        for (struct block *b = arenas[a]; b; b = b->next)
            if (b->used) {
                used[a] += b->size;
                blocks[a]++;
                uintptr_t owner = (uintptr_t)b->owner;
                uintptr_t base = (uintptr_t)guest_fibers;
                if (owner >= base && owner < base + sizeof(guest_fibers)) {
                    size_t delta = owner - base;
                    unsigned index = (unsigned)(delta / sizeof(struct guest_fiber));
                    size_t field = delta % sizeof(struct guest_fiber);
                    if (guest_fibers[index].state == GUEST_DONE &&
                        (field == offsetof(struct guest_fiber, heap_owner) ||
                         field == offsetof(struct guest_fiber, compiler_heap) ||
                         field == offsetof(struct guest_fiber, compiler_code_heap))) {
                        dead_task_bytes += b->size;
                        dead_task_blocks++;
                    }
                }
            }
    printf("zc: ready=%d failed=%d modules=%lu data=%lu/%u code=%lu/%u allocations=%lu\n", ready,
           failed, (unsigned long)loaded_modules, (unsigned long)used[0], DATA_BYTES,
           (unsigned long)used[1], CODE_BYTES, (unsigned long)(blocks[0] + blocks[1]));
    printf("dead_task_heaps: bytes=%lu blocks=%lu\n",
           (unsigned long)dead_task_bytes, (unsigned long)dead_task_blocks);
    if (last_runtime_failure[0])
        printf("last_runtime_failure: %s\n", last_runtime_failure);
    if (last_unresolved_symbol[0])
        printf("last_unresolved_symbol: %s\n", last_unresolved_symbol);
    printf("compiler_recovery: errors=%lu active=%d\n",
           (unsigned long)compiler_recovery_errors, compiler_recovery_active);
    printf("desktop: winmgr=%d gterm=%d windowdemo=%d presented_frames=%lu\n",
           source_winmgr_active, gui_terminal_active, window_demo_loaded,
           (unsigned long)guest_task_frame_count);
    printf("text_framebuffer: raw=%08lx alias=%08lx bytes=%lu busy=%lu direct=%d\n",
           (unsigned long)guest_text_globals[2],
           (unsigned long)guest_text_globals[3],
           (unsigned long)guest_text_globals[9],
           (unsigned long)guest_text_globals[12],
           guest_source_direct_framebuffer_active());
    printf("direct_framebuffer: frames=%lu missing=%lu first=%08lx center=%08lx nonzero=%lu\n",
           (unsigned long)guest_direct_fb_frames,
           (unsigned long)guest_direct_fb_missing,
           (unsigned long)guest_direct_fb_first_pixel,
           (unsigned long)guest_direct_fb_center_pixel,
           (unsigned long)guest_direct_fb_nonzero);
    printf("mesh_overlay: calls=%lu gate_skips=%lu resource_skips=%lu range_skips=%lu applied=%lu pixels=%lu\n",
           (unsigned long)guest_mesh_overlay_calls,
           (unsigned long)guest_mesh_overlay_gate_skips,
           (unsigned long)guest_mesh_overlay_resource_skips,
           (unsigned long)guest_mesh_overlay_range_skips,
           (unsigned long)guest_mesh_overlay_applied_frames,
           (unsigned long)guest_mesh_overlay_pixels);
    printf("mesh_overlay_frame: rgba=%lu indexed=%lu sample=%lu raw=%08lx scanout=%08lx\n",
           (unsigned long)guest_mesh_overlay_rgba_frames,
           (unsigned long)guest_mesh_overlay_indexed_frames,
           (unsigned long)guest_mesh_overlay_sample_index,
           (unsigned long)guest_mesh_overlay_sample_rgba,
           (unsigned long)guest_mesh_overlay_sample_scanout);
    printf("mesh_overlay_colors: zero=%lu nonzero=%lu\n",
           (unsigned long)guest_mesh_overlay_zero_pixels,
           (unsigned long)guest_mesh_overlay_nonzero_pixels);
    printf("mesh_overlay_retirement: retired=%lu pending=%lu\n",
           (unsigned long)guest_mesh_retired_pixels,
           (unsigned long)guest_mesh_retired_pending);
    struct guest_fiber *system_server = &guest_fibers[GUEST_SYSTEM];
    printf("system_server: running=%d separate=%d idle=%d queued=%d\n",
           system_server->state == GUEST_RUNNABLE,
           system_server->state == GUEST_RUNNABLE,
           system_server->state == GUEST_RUNNABLE && !!(*guest_flags(system_server) & GUEST_IDLE),
           system_server->state == GUEST_RUNNABLE &&
               guest_job_head(system_server)->next != guest_job_head(system_server));
    printf("guest_current=%u current_name=%s focus_index=%ld\n",
           guest_current,
           (const char *)((unsigned char *)guest_fibers[guest_current].words + guest_name_off),
           valid_guest_task(guest_focus_task)
               ? (long)(find_guest_task(guest_focus_task) - guest_fibers) : -1L);
    printf("keyboard_focus=%s index=%ld\n", keyboard_focus
           ? (const char *)((unsigned char *)keyboard_focus->words + guest_name_off)
           : "none", keyboard_focus
           ? (long)(keyboard_focus - guest_fibers) : -1L);
    if (keyboard_focus) {
        void *last_filter = *(void **)((unsigned char *)keyboard_focus->words +
                                       guest_input_filter_off);
        void *next_filter = *(void **)((unsigned char *)keyboard_focus->words +
                                       guest_next_filter_off);
        struct guest_fiber *last_fiber = find_guest_task(last_filter);
        struct guest_fiber *next_fiber = find_guest_task(next_filter);
        printf("keyboard_focus_filters: flags=0x%08x last=%s/%ld next=%s/%ld\n",
               *guest_flags(keyboard_focus),
               last_fiber ? (const char *)((unsigned char *)last_fiber->words +
                                            guest_name_off) : "dead",
               last_fiber ? (long)(last_fiber - guest_fibers) : -1L,
               next_fiber ? (const char *)((unsigned char *)next_fiber->words +
                                            guest_name_off) : "dead",
               next_fiber ? (long)(next_fiber - guest_fibers) : -1L);
    }
    for (unsigned i = 0; i < GUEST_TASKS; i++) {
        struct guest_fiber *fiber = &guest_fibers[i];
        if (fiber->state != GUEST_RUNNABLE)
            continue;
        void *parent_words = i
            ? *(void **)((unsigned char *)fiber->words + guest_parent_off) : NULL;
        struct guest_fiber *parent = parent_words ? find_guest_task(parent_words) : NULL;
        unsigned queued = 0;
        struct guest_job *queue = guest_job_head(fiber);
        for (struct guest_job *job = queue->next; job != queue && queued < 65535;
             job = job->next)
            queued++;
        printf("guest_task[%u]: name=%s parent=%s kill=%d ending=%d wait=%d key_wait=%d queued=%u\n",
               i, (const char *)((unsigned char *)fiber->words + guest_name_off),
               parent ? (const char *)((unsigned char *)parent->words + guest_name_off) : "none",
               fiber->kill_requested, fiber->ending, fiber->wait_kind,
               fiber->key_wait_active, queued);
        struct guest_fiber *wait_target = fiber->wait_slot
            ? find_guest_task(*(void **)fiber->wait_slot) : NULL;
        if (fiber->wait_kind != GUEST_WAIT_NONE)
            printf("  wait_target=%s/%ld active_job=%p source_job=%d\n",
                   wait_target ? (const char *)((unsigned char *)wait_target->words +
                                                  guest_name_off) : "none",
                   wait_target ? (long)(wait_target - guest_fibers) : -1L,
                   (void *)fiber->active_jobs, fiber->source_job_active);
        printf("  task_docs: put=%p display=%p border=%p\n",
               *(void **)((unsigned char *)fiber->words + guest_put_doc_off),
               *(void **)((unsigned char *)fiber->words + guest_display_doc_off),
               *(void **)((unsigned char *)fiber->words + guest_border_doc_off));
        printf("  task_window: show=%08x inhibit=%08x rect=%ld,%ld,%ld,%ld\n",
               *(uint32_t *)((unsigned char *)fiber->words + guest_display_flags_off),
               *(uint32_t *)((unsigned char *)fiber->words + guest_win_inhibit_off),
               *(int64_t *)((unsigned char *)fiber->words + guest_win_left_off),
               *(int64_t *)((unsigned char *)fiber->words + guest_win_right_off),
               *(int64_t *)((unsigned char *)fiber->words + guest_win_top_off),
               *(int64_t *)((unsigned char *)fiber->words + guest_win_bottom_off));
    }
    if (keyboard_focus)
        printf("user_command: original_loop=%d statements=%lu\n",
               keyboard_focus->user_prompt_reader != NULL,
               (unsigned long)keyboard_focus->user_statements);
    printf("user_compiler_calls: lex=%lu statement=%lu\n",
           (unsigned long)user_compiler_lex_calls,
           (unsigned long)user_compiler_statement_calls);
    if (keyboard_focus) {
        unsigned count = 0;
        for (struct user_compiler *compiler = keyboard_focus->user_compilers;
             compiler && count < 8; compiler = compiler->next, count++) {
            int64_t flags = *(int64_t *)(compiler->mirror + guest_cc_flags_off);
            int64_t token = *(int64_t *)(compiler->mirror + guest_cc_token_off);
            printf("user_compiler[%u]: prompt=%d flags=0x%lx token=%ld native=%d lex=%d pending=%d defer=%d input=%d doc=%d code=%p statements=%lu\n",
                   count, !!(flags & 0x002), (unsigned long)flags, (long)token,
                   compiler->native != NULL, compiler->lex != NULL,
                   compiler->lex ? compiler->lex->port_lex_pending : -1,
                   compiler->lex ? compiler->lex->port_defer_statement_lex : -1,
                   compiler->input != NULL, compiler->doc.input != NULL,
                   (void *)compiler->code,
                   (unsigned long)keyboard_focus->user_statements);
        }
    }
    printf("virtio_keyboard: ready=%d key_events=%lu last_code=%u last_value=%lu\n",
           zc_virtio_keyboard_ready(),
           (unsigned long)zc_virtio_keyboard_event_count(),
           (unsigned)zc_virtio_keyboard_last_code(),
           (unsigned long)zc_virtio_keyboard_last_value());
    zc_usb_status();
    printf("keyboard_route: polls=%lu read=%lu posted=%lu dropped=%lu last=%ld/%ld/%ld target=%ld flags=0x%lx next=%ld next_flags=0x%lx\n",
           (unsigned long)guest_keyboard_route_polls,
           (unsigned long)guest_keyboard_route_reads,
           (unsigned long)guest_keyboard_route_posts,
           (unsigned long)guest_keyboard_route_drops,
           (long)guest_keyboard_route_last_type,
           (long)guest_keyboard_route_last_arg1,
           (long)guest_keyboard_route_last_arg2,
           (long)guest_keyboard_route_last_target,
           (unsigned long)guest_keyboard_route_initial_flags,
           (long)guest_keyboard_route_next_filter,
           (unsigned long)guest_keyboard_route_next_flags);
    printf("keyboard_focus_poll_changes: count=%lu first=%ld->%ld last=%ld->%ld current=%ld\n",
           (unsigned long)guest_keyboard_focus_changes_during_poll,
           (long)guest_keyboard_focus_change_first_old,
           (long)guest_keyboard_focus_change_first_new,
           (long)guest_keyboard_focus_change_last_old,
           (long)guest_keyboard_focus_change_last_new,
           find_guest_task(guest_focus_task)
               ? (long)(find_guest_task(guest_focus_task) - guest_fibers) : -1L);
    printf("keyboard_route_final_target: index=%ld\n",
           (long)guest_keyboard_route_final_target);
    printf("keyboard_route_event_target: index=%ld\n",
           (long)guest_keyboard_route_event_target);
    printf("keyboard_post_route: initial=%ld flags=0x%lx final=%ld flags=0x%lx hops=%ld\n",
           (long)guest_keyboard_post_initial_target,
           (unsigned long)guest_keyboard_post_initial_flags,
           (long)guest_keyboard_post_final_target,
           (unsigned long)guest_keyboard_post_final_flags,
           (long)guest_keyboard_post_filter_hops);
    printf("keyboard_event_routes: count=%lu\n",
           (unsigned long)guest_key_route_trace_count);
    printf("focus_change_trace: next_calls=%lu old=%ld new=%ld invalid_resets=%lu invalid_task=%ld cancel_restores=%lu master=%ld\n",
           (unsigned long)guest_focus_next_calls,
           (long)guest_focus_next_old, (long)guest_focus_next_new,
           (unsigned long)guest_focus_invalid_resets,
           (long)guest_focus_invalid_task,
           (unsigned long)guest_focus_cancel_restores,
           (long)guest_focus_cancel_master);
    uint64_t route_trace_count = guest_key_route_trace_count < GUEST_KEY_ROUTE_TRACE_MAX
        ? guest_key_route_trace_count : GUEST_KEY_ROUTE_TRACE_MAX;
    uint64_t route_trace_start = guest_key_route_trace_count - route_trace_count;
    for (uint64_t i = 0; i < route_trace_count; i++) {
        uint64_t slot = (route_trace_start + i) % GUEST_KEY_ROUTE_TRACE_MAX;
        printf("  key_route[%lu]: type=%ld target=%ld recipient=%ld scan=0x%016lx\n",
               (unsigned long)i, (long)guest_key_route_trace_type[slot],
               (long)guest_key_route_trace_target[slot],
               (long)guest_key_route_trace_recipient[slot],
               (unsigned long)guest_key_route_trace_scan[slot]);
    }
    printf("host_key_path: message_scan=%lu key_scan=%lu key_get=%lu put_key=%lu last_char=%ld task=%ld doc_active=%d\n",
           (unsigned long)guest_host_message_scan_calls,
           (unsigned long)guest_host_key_scan_calls,
           (unsigned long)guest_host_key_get_calls,
           (unsigned long)guest_host_put_key_calls,
           (long)guest_host_put_key_last_char,
           (long)guest_host_put_key_last_task,
           guest_host_put_key_last_doc_active);
    printf("message_scan_keys: last_task=%ld last_consumer=%ld last=%ld/%ld/%016lx",
           (long)guest_message_scan_last_task,
           (long)guest_message_scan_last_consumer,
           (long)guest_message_scan_last_code,
           (long)guest_message_scan_last_arg1,
           (unsigned long)guest_message_scan_last_arg2);
    for (unsigned i = 0; i < GUEST_TASKS; i++)
        if (guest_message_scan_key_hits[i][0] || guest_message_scan_key_hits[i][1])
            printf(" task%u=%lu/%lu", i,
                   (unsigned long)guest_message_scan_key_hits[i][0],
                   (unsigned long)guest_message_scan_key_hits[i][1]);
    printf("\n");
    printf("keyboard_bitmap: left=%d right=%d ctrl=%d esc=%d updates=%lu misses=%lu\n",
           guest_keyboard_bitmap_read("down_bitmap", 0x4b),
           guest_keyboard_bitmap_read("down_bitmap", 0x4d),
           guest_keyboard_bitmap_read("down_bitmap", 0x1d),
           guest_keyboard_bitmap_read("down_bitmap", 0x01),
           (unsigned long)guest_keyboard_bitmap_updates,
           (unsigned long)guest_keyboard_bitmap_misses);
    printf("xcal_key_dequeues: count=%lu last=%ld/%ld/0x%016lx task=%ld\n",
           (unsigned long)guest_xcal_key_dequeues,
           (long)guest_xcal_last_dequeue_code,
           (long)guest_xcal_last_dequeue_ch,
           (unsigned long)guest_xcal_last_dequeue_scan,
           (long)guest_xcal_last_dequeue_task);
    printf("xcal_key_jobdels: count=%lu\n",
           (unsigned long)guest_xcal_key_deletes);
    printf("xcal_message_scans: count=%lu last_task=%ld\n",
           (unsigned long)guest_xcal_message_scans,
           (long)guest_xcal_last_scan_task);
    printf("xcal_message_scan_queue: nonempty_scans=%lu first_code=%ld focused_posts=%lu last_post=%ld/0x%016lx\n",
           (unsigned long)guest_xcal_scans_with_pending,
           (long)guest_xcal_last_pending_code,
           (unsigned long)guest_xcal_focus_posts,
           (long)guest_xcal_last_focus_post_type,
           (unsigned long)guest_xcal_last_focus_post_scan);
    printf("keyboard_final_target: index=%ld flags=0x%08lx name=%s\n",
           (long)guest_keyboard_last_final_target,
           (unsigned long)guest_keyboard_last_final_target_flags,
           guest_keyboard_last_final_target >= 0 &&
                   guest_keyboard_last_final_target < GUEST_TASKS &&
                   guest_fibers[guest_keyboard_last_final_target].state != GUEST_UNUSED
               ? (const char *)((unsigned char *)guest_fibers[
                     guest_keyboard_last_final_target].words + guest_name_off)
               : "none");
    if (gui_terminal_active) {
        (void)zc_call("BootstrapGuiTerminalKeyEventCount", &gui_key_events);
        (void)zc_call("BootstrapGuiTerminalLastKeyChar", &gui_last_char);
        (void)zc_call("BootstrapGuiTerminalLastScan", &gui_last_scan);
        (void)zc_call("BootstrapGuiTerminalEditorActive", &gui_editor_active);
        (void)zc_call("BootstrapGuiTerminalEditorRaw", &gui_editor_raw);
        printf("gui_keyboard: key_events=%ld last_char=%ld last_scan=0x%02lx\n",
               (long)gui_key_events, (long)gui_last_char,
               (unsigned long)gui_last_scan);
        printf("gui_editor_active=%ld raw=%ld\n",
               (long)gui_editor_active, (long)gui_editor_raw);
    }
    if (gui_terminal_active &&
        zc_call("BootstrapGuiTerminalWindowState", &gui_terminal_window) == 0)
        printf("gterm_window=0x%08lx task/show/display_doc/put_doc/border_doc/geometry\n",
               (unsigned long)gui_terminal_window);
    printf("scanout: nonblack_pixels=%lu of %lu\n",
           (unsigned long)scanout_nonblack,
           (unsigned long)(zeal_fb_screen_width() * zeal_fb_screen_height()));
    /* Keep audio diagnostics last and unconditional. A missing Pi platform
     * flag is itself important evidence: the sound hook would otherwise be
     * routed to VirtIO and the Pi PWM state would never be initialized. */
    {
        printf("pi4_audio: target_pi=%llu ready=%llu beep_calls=%llu tone_calls=%llu note=%llu hz=%llu "
               "fsel4=%08llx cmctl=%08llx cmdiv=%08llx pwmctl=%08llx "
               "rng1=%08llx dat1=%08llx rng2=%08llx dat2=%08llx init_stage=%llu\n",
               (unsigned long long)zc_pi4_audio_debug(0),
               (unsigned long long)zc_pi4_audio_debug(1),
               (unsigned long long)zc_pi4_audio_debug(2),
               (unsigned long long)zc_pi4_audio_debug(3),
               (unsigned long long)zc_pi4_audio_debug(4),
               (unsigned long long)zc_pi4_audio_debug(5),
               (unsigned long long)zc_pi4_audio_debug(6),
               (unsigned long long)zc_pi4_audio_debug(7),
               (unsigned long long)zc_pi4_audio_debug(8),
               (unsigned long long)zc_pi4_audio_debug(9),
               (unsigned long long)zc_pi4_audio_debug(10),
               (unsigned long long)zc_pi4_audio_debug(11),
               (unsigned long long)zc_pi4_audio_debug(12),
               (unsigned long long)zc_pi4_audio_debug(13),
               (unsigned long long)zc_pi4_audio_debug(14));
    }
}
int zc_selftest(void) {
    int64_t result = 0;
    zc_init(NULL, 0, NULL);
    if (!ready || zc_load("/Kernel/QuickSort.ZC") || zc_load("/Tests/SortCaller.ZC") ||
        zc_call("SortChecks", &result) || result != 63) {
        printf("zc: compatibility FAIL result=%ld\n", (long)result);
        return -1;
    }
    if (zc_call("NextRun", &result) || result != 2 || zc_load("/Tests/Session.ZC") ||
        zc_call("SessionChecks", &result) || result != 127) {
        printf("zc: session FAIL result=%ld\n", (long)result);
        return -1;
    }
    if (zc_load("/Tests/Capacity.ZC") || zc_call("CapacityChecks", &result) || result != 648) {
        printf("zc: capacity FAIL result=%ld\n", (long)result);
        return -1;
    }
    zc_output("zc: upstream QuickSort + persistent modules OK\n");
    zc_status();
    return 0;
}
