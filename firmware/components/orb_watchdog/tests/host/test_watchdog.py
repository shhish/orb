"""Fault injection of production watchdog, display fences and LVGL ownership hooks.

Invoked by radio_link_host in simulator CTest; no device or IDF build is needed.
"""

import os
import shlex
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[5]
component = root / "firmware/components/orb_watchdog"
work = Path(sys.argv[1]).resolve()
work.mkdir(parents=True, exist_ok=True)
stubs = {
    "esp_err.h": """#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_NOT_FOUND 1
#define ESP_ERR_NO_MEM 2
""",
    "esp_attr.h": "#define RTC_NOINIT_ATTR\n#define DRAM_ATTR\n#define IRAM_ATTR\n",
    "esp_check.h": """#include <assert.h>
#define ESP_RETURN_ON_FALSE(ok, err, tag, msg) do {if (!(ok)) return err;} while (0)
#define ESP_ERROR_CHECK(err) assert((err)==0)
#define ESP_RETURN_ON_ERROR(expr, tag, msg) do {int e=(expr); if (e) return e;} while (0)
""",
    "esp_private/panic_internal.h": "typedef struct {int reason;} panic_info_t;\n",
    "esp_system.h": """#include "esp_err.h"
typedef int esp_reset_reason_t;
#define ESP_RST_PANIC 4
#define ESP_RST_TASK_WDT 6
#define ESP_RST_INT_WDT 5
#define ESP_RST_WDT 7
int esp_reset_reason(void);
_Noreturn void esp_system_abort(const char *);
""",
    "esp_task_wdt.h": "int esp_task_wdt_status(void *);\nint esp_task_wdt_add(void *);\nint esp_task_wdt_delete(void *);\nint esp_task_wdt_reset(void);\n",
    "esp_timer.h": """#include <stdint.h>
#define ESP_TIMER_TASK 0
typedef void *esp_timer_handle_t;
typedef struct {void (*callback)(void *); void *arg; int dispatch_method; const char *name; bool skip_unhandled_events;} esp_timer_create_args_t;
int64_t esp_timer_get_time(void);
int esp_timer_create(const esp_timer_create_args_t *,esp_timer_handle_t *);
int esp_timer_start_periodic(esp_timer_handle_t,uint64_t);
int esp_timer_delete(esp_timer_handle_t);
""",
    "freertos/FreeRTOS.h": """#pragma once
#include <stddef.h>
typedef int portMUX_TYPE;
typedef unsigned TickType_t;
typedef void *TaskHandle_t;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) do {(void)(p); assert(!in_timer); critical_entries++;} while (0)
#define portEXIT_CRITICAL(p) ((void)(p))
#define pdMS_TO_TICKS(ms) (ms)
#define pdPASS 1
""",
    "freertos/task.h": """#include "FreeRTOS.h"
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskDelay(unsigned);
""",
    "soc/soc.h": "#define REG_READ(reg) (reg)\n",
    "soc/extmem_reg.h": "#define EXTMEM_CACHE_ILG_INT_ST_REG 32\n#define EXTMEM_CORE0_ACS_CACHE_INT_ST_REG 1\n#define EXTMEM_CORE1_ACS_CACHE_INT_ST_REG 2\n",
}
for name, body in stubs.items():
    path = work / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(body)

watchdog = (component / "orb_watchdog.c").read_text()
lvgl = (root / "firmware/third_party/lvgl__lvgl/src/osal/lv_freertos.c").read_text()
lock = lvgl[lvgl.index("lv_result_t lv_mutex_lock(") : lvgl.index("lv_result_t lv_mutex_lock_isr(")]
sync = lvgl[
    lvgl.index("lv_result_t lv_thread_sync_wait(") : lvgl.index(
        "lv_result_t lv_thread_sync_signal("
    )
]
unlock = lvgl[
    lvgl.index("lv_result_t lv_mutex_unlock(") : lvgl.index("lv_result_t lv_mutex_delete(")
]
display = (root / "firmware/components/orb_display/orb_display.c").read_text()
wait_header = (root / "firmware/components/orb_display/orb_display_wait.h").read_text()
fences = wait_header[wait_header.index("static void queue_job(") :]
flush_wait = display[
    display.index("static void flush_wait_cb(") : display.index("/* Admission costs")
]
board = (root / "firmware/components/orb_board/board_ws175c.c").read_text()
drain = board[
    board.index("static esp_err_t lcd_drain(") : board.index("static esp_err_t lcd_recycle(")
]
source = r"""
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include "orb_watchdog.h"
static int64_t now=1000;
static bool subscribed, park, lose_queue, lose_completion, wrong_generation, dma_timeout;
static unsigned feeds, aborted, delay_count, timer_creates, timer_starts, timer_deletes, critical_entries;
static bool in_timer, fail_create, fail_start, inject_progress;
static void (*timer_callback)(void *);
static uintptr_t current_task=1;
static jmp_buf escape;
static unsigned load_with_interference(const atomic_uint *p);
#undef atomic_load
#define atomic_load(p) load_with_interference(p)
"""
source += watchdog
source += r"""
static unsigned load_with_interference(const atomic_uint *p) {
    unsigned result=atomic_load_explicit(p,memory_order_seq_cst);
    if (p==&s_words[0] && inject_progress) {
        /* Model a writer on the other CPU halfway through the word copy. */
        inject_progress=false;
        unsigned entries=critical_entries;
        in_timer=false; orb_watchdog_progress(); in_timer=true;
        critical_entries=entries; /* Foreign CPU's lock is not the reader's. */
    }
    return result;
}
int64_t esp_timer_get_time(void) {return now;}
int esp_reset_reason(void) {return 4;}
_Noreturn void esp_system_abort(const char *s) {(void)s; aborted++; longjmp(escape,1);}
TaskHandle_t xTaskGetCurrentTaskHandle(void) {return (void *)current_task;}
int esp_task_wdt_status(void *p) {(void)p; return subscribed ? 0 : 1;}
int esp_task_wdt_add(void *p) {(void)p; assert(!subscribed); subscribed=true; return 0;}
int esp_task_wdt_delete(void *p) {(void)p; assert(subscribed); subscribed=false; return 0;}
int esp_task_wdt_reset(void) {assert(subscribed); feeds++; return 0;}
int esp_timer_create(const esp_timer_create_args_t *args,esp_timer_handle_t *timer) {
    timer_creates++;
    assert(args->callback==supervisor && !strcmp(args->name,"orb_watchdog") && !args->arg);
    assert(args->dispatch_method==ESP_TIMER_TASK && args->skip_unhandled_events);
    if (fail_create) return ESP_ERR_NO_MEM;
    timer_callback=args->callback; *timer=(void *)1; return 0;
}
int esp_timer_start_periodic(esp_timer_handle_t timer,uint64_t period) {
    timer_starts++; assert(timer==(void *)1 && period==100000); return fail_start ? ESP_ERR_NO_MEM : 0;
}
int esp_timer_delete(esp_timer_handle_t timer) {timer_deletes++; assert(timer==(void *)1); return 0;}
static unsigned check(void) {
    unsigned before=critical_entries;
    in_timer=true;
    unsigned fault=sample();
    in_timer=false;
    assert(critical_entries==before);
    return fault;
}
void vTaskDelay(unsigned ticks) {delay_count++; now+=(int64_t)ticks*1000; if (park && s_display_fault) longjmp(escape,1);}
void __real_esp_panic_handler(panic_info_t *info) {(void)info;}
#define ESP_PLATFORM 1
#define pdTRUE 1
#define LV_RESULT_OK 0
#define LV_RESULT_INVALID 1
#define LV_LOG_ERROR(...) ((void)0)
#define portMAX_DELAY 0xffffffffu
typedef int lv_result_t;
typedef int BaseType_t;
typedef struct {int xMutex;} lv_mutex_t;
static struct {lv_mutex_t lv_general_mutex;} global;
#define globals (&global)
static void prvCheckMutexInit(lv_mutex_t *m) {(void)m;}
static int recursion;
static unsigned last_sync_wait;
static bool notify_result=true;
#define LV_USE_FREERTOS_TASK_NOTIFY 1
#define pdFALSE 0
#define _enter_critical() ((void)0)
#define _exit_critical() ((void)0)
typedef struct {int xSyncSignal; TaskHandle_t xTaskToNotify;} lv_thread_sync_t;
static void prvCheckCondInit(lv_thread_sync_t *c) {(void)c;}
static void *xSemaphoreGetMutexHolder(int m) {(void)m; return recursion ? (void *)current_task : NULL;}
static unsigned ulTaskNotifyTake(int clear,unsigned wait) {assert(clear==1); last_sync_wait=wait; return notify_result;}
static int xSemaphoreTakeRecursive(int m,unsigned wait) {(void)m; (void)wait; recursion++; return 1;}
static int xSemaphoreGiveRecursive(int m) {(void)m; assert(recursion>0); recursion--; return 1;}
static const char *pcTaskGetName(void *p) {(void)p; return "main";}
"""
source += lock + unlock + sync
source += r"""
typedef struct {atomic_uint completed; bool result;} display_completion_t;
typedef struct {unsigned generation; display_completion_t *completion;} job_t;
static atomic_uint s_generation, s_flush_completed;
static unsigned s_flush_generation;
static int s_jobs, s_flush_done;
static bool s_flush_pending;
typedef void lv_display_t;
static int xQueueSend(int q,const job_t *j,unsigned wait) {
    (void)q; assert(wait==3000);
    if (lose_queue) return 0;
    if (j->completion && !lose_completion) {
        j->completion->result=true;
        atomic_store(&j->completion->completed,j->generation+(wrong_generation ? 1 : 0));
    }
    return 1;
}
static void xSemaphoreGive(int s) {(void)s;}
static void xSemaphoreTake(int s,unsigned ticks) {(void)s; now+=(int64_t)ticks*1000;}
"""
source += fences + flush_wait
source += r"""
#define ESP_ERR_TIMEOUT 3
#define ESP_LOGE(...) ((void)0)
typedef int spi_transaction_t;
static int s_inflight, s_lcd;
static int spi_device_get_trans_result(int lcd,spi_transaction_t **t,unsigned timeout) {
    (void)lcd; assert(timeout>0 && timeout<=3000);
    if (dma_timeout) return ESP_ERR_TIMEOUT;
    static int transaction; *t=&transaction; return ESP_OK;
}
"""
source += drain
source += r"""
int main(void) {
    fail_create=true; assert(orb_watchdog_start()==ESP_ERR_NO_MEM && !s_started);
    assert(timer_creates==1 && !timer_starts && !timer_deletes);
    fail_create=false; fail_start=true;
    assert(orb_watchdog_start()==ESP_ERR_NO_MEM && !s_started);
    assert(timer_creates==2 && timer_starts==1 && timer_deletes==1);
    fail_start=false;
    assert(orb_watchdog_start()==0 && s_started);
    assert(orb_watchdog_start()==0 && timer_creates==3 && timer_starts==2);
    orb_watchdog_ui_start(); assert(subscribed);
    now+=4000000; assert(!check());
    now++; assert(check()==1);
    orb_watchdog_progress(); assert(feeds==1 && !check());
    orb_watchdog_awake(false); assert(!subscribed);
    now+=60000000; assert(!check());
    lv_mutex_t *m=&global.lv_general_mutex;
    m->xMutex=1;
    lv_thread_sync_t condition={0};
    assert(lv_thread_sync_wait(&condition)==LV_RESULT_OK && last_sync_wait==portMAX_DELAY);
    lv_mutex_lock(m);
    assert(lv_thread_sync_wait(&condition)==LV_RESULT_OK && last_sync_wait==3000);
     int64_t began=s_lock_at;
    now+=3000000; lv_mutex_lock(m); assert(s_depth==2 && s_lock_at==began);
    lv_mutex_unlock(m); assert(s_depth==1 && s_lock_at==began);
    now+=1000001; assert(check()==2 && !strcmp(s_snapshot.lock_owner,"main"));
    lv_mutex_unlock(m); assert(s_depth==0 && !check());
    orb_watchdog_lv_lock("old");
    current_task=2; orb_watchdog_lv_lock("new"); assert(s_depth==1);
    current_task=1; orb_watchdog_lv_unlock(); assert(s_depth==1 && !strcmp(s_owner,"new"));
    current_task=2; orb_watchdog_lv_unlock(); assert(s_depth==0);
    current_task=1;
    lv_mutex_lock(m); notify_result=false; park=true;
    if (!setjmp(escape)) {lv_thread_sync_wait(&condition); assert(!"lost render completion returned");}
    park=false; notify_result=true; assert(s_display_fault); s_display_fault=false; publish();
    lv_mutex_unlock(m);
    orb_watchdog_awake(true); assert(subscribed && !check());
    orb_watchdog_display_complete(); assert(s_display_at==now);
    /* An interrupted publisher cannot block the timer or expose a torn
     * timestamp. Defer that check, then expire the coherent observation. */
    assert(!check());
    atomic_fetch_add(&s_sequence,1);
    now+=5000000; assert(!check());
    atomic_fetch_add(&s_sequence,1); assert(check()==1);
    __wrap_esp_panic_handler(NULL);
    assert(s_receipt.magic==RECEIPT_MAGIC && s_receipt.data.cache_illegal==32);
    assert(s_receipt.data.cache_access0==1 && s_receipt.data.cache_access1==2);
    s_started=false; assert(orb_watchdog_start()==0);
    orb_watchdog_breadcrumb_t crumb;
    assert(orb_watchdog_breadcrumb(&crumb) && crumb.fault==1 && crumb.progress==1);
    job_t job={0}; assert(command_wait(&job));
    atomic_store(&s_generation, UINT32_MAX);
    assert(command_wait(&job) && job.generation==0);
    for (unsigned fault=0; fault<3; fault++) {
        lose_queue=fault==0; lose_completion=fault==1; wrong_generation=fault==2;
        park=true;
        if (!setjmp(escape)) {command_wait(&job); assert(!"expired fence returned");}
        park=false; assert(s_display_fault); s_display_fault=false; publish();
    }
    lose_queue=lose_completion=wrong_generation=false;
    s_flush_generation=9; s_flush_pending=true;
    flush_complete(9); flush_wait_cb(NULL); assert(!s_flush_pending);
    s_flush_generation=10; park=true;
    if (!setjmp(escape)) {flush_wait_cb(NULL); assert(!"stale completion accepted");}
    park=false; assert(s_display_fault); s_display_fault=false; publish();
    s_inflight=3; assert(lcd_drain()==0 && s_inflight==0);
    s_inflight=3; dma_timeout=park=true;
    if (!setjmp(escape)) {lcd_drain(); assert(!"DMA ownership recycled");}
    park=false; assert(s_inflight==3 && s_display_fault && check()==3);
    in_timer=true;
    if (!setjmp(escape)) {timer_callback(NULL); assert(!"supervisor returned");}
    in_timer=false;
    assert(aborted==1);
    s_display_fault=false; publish(); orb_watchdog_progress();
    in_timer=true; timer_callback(NULL); in_timer=false;
    /* Full-width timestamps survive the low word and long uptimes. */
    now=INT64_C(0x100000000)+1000; orb_watchdog_progress(); assert(!check());
    now+=4000000; assert(!check()); now++; assert(check()==1);
    now=INT64_C(0x100000000000)+1000; orb_watchdog_progress(); assert(!check());
    now+=4000001; assert(check()==1);
    orb_watchdog_progress(); assert(!check());
    unsigned progress=s_snapshot.progress;
    now+=4000001; inject_progress=true;
    assert(!check() && !inject_progress && s_snapshot.progress==progress);
    assert(!check() && s_snapshot.progress==progress+1);
    puts("watchdog timer/lock-free snapshot/sleep/recursion/panic capture/fence generation/DMA ownership passed");
}
"""
path = work / "test.c"
path.write_text(source)
binary = work / "test"
subprocess.run(
    [
        "clang",
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-variable",
        "-Wno-unused-parameter",
        "-Wno-pointer-bool-conversion",
        "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all",
        f"-I{work}",
        f"-I{component / 'include'}",
        f"-I{component}",
        str(path),
        "-o",
        str(binary),
    ],
    check=True,
)
subprocess.run([str(binary)], check=True)

# Run the actual CMake policy fragment without configuring or building ESP-IDF.
cmake = (root / "firmware/CMakeLists.txt").read_text()
policy = cmake[cmake.index("# Deliberate JTAG sessions") : cmake.index("# These callers")]
policy = policy.replace(
    "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults", str(root / "firmware/sdkconfig.defaults")
)
for debug, ocd, panic, channel, success in [
    (False, False, True, "dev", True),
    (False, True, True, "dev", False),
    (False, False, False, "dev", False),
    (True, True, True, "dev", True),
    (True, True, True, "stable", False),
    (False, True, True, "stable", False),
]:
    script = work / "policy.cmake"
    script.write_text(
        f"set(ORB_JTAG_DEBUG {int(debug)})\nset(CONFIG_ESP_DEBUG_OCDAWARE {int(ocd)})\n"
        f"set(CONFIG_ESP_TASK_WDT_PANIC {int(panic)})\nset(ORB_BUILD_CHANNEL {channel})\n" + policy
    )
    result = subprocess.run(["cmake", "-P", str(script)], capture_output=True, text=True)
    assert (result.returncode == 0) == success, result.stderr
print("normal/debug/release recovery configuration policy passed")

# Last assignment wins in Kconfig: a stale contradictory defaults line must
# fail even if an earlier line still looks like the accepted policy.
for drift in ("CONFIG_ESP_DEBUG_OCDAWARE=y", "# CONFIG_ESP_TASK_WDT_PANIC is not set"):
    defaults = work / "sdkconfig.defaults"
    defaults.write_text((root / "firmware/sdkconfig.defaults").read_text() + "\n" + drift + "\n")
    script = work / "drift.cmake"
    script.write_text(
        "set(CONFIG_ESP_TASK_WDT_PANIC 1)\n"
        + policy.replace(str(root / "firmware/sdkconfig.defaults"), str(defaults))
    )
    assert subprocess.run(["cmake", "-P", str(script)], capture_output=True).returncode != 0

# Exercise wrapper argument selection with a fake IDF executable. This neither
# configures nor compiles ESP-IDF and never opens a board transport.
fake_idf = work / "fake-idf"
fake_idf.mkdir(exist_ok=True)
(fake_idf / "export.sh").write_text(f'export PATH={shlex.quote(str(fake_idf))}:"$PATH"\n')
executable = fake_idf / "idf.py"
executable.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
executable.chmod(0o755)
for args, debug in ((["build"], False), (["--jtag-debug", "build"], True)):
    result = subprocess.run(
        ["bash", str(root / "scripts/idf.sh"), *args],
        env={**os.environ, "IDF_PATH": str(fake_idf)},
        capture_output=True,
        text=True,
        check=True,
    )
    assert f"ORB_JTAG_DEBUG={'ON' if debug else 'OFF'}" in result.stdout
    assert ("build-jtag" in result.stdout) == debug
result = subprocess.run(
    ["bash", str(root / "scripts/idf.sh"), "--channel", "stable", "--jtag-debug", "build"],
    env={**os.environ, "IDF_PATH": str(fake_idf)},
    capture_output=True,
    text=True,
)
assert result.returncode == 2 and "cannot be used" in result.stderr
print("defaults drift and isolated JTAG wrapper selection passed")
