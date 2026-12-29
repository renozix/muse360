// Registro, reloj y estadísticas que comparten todas las fases.
#include "probe.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "../../plat.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"

static u32 g_passed;
static u32 g_failed;

void probe_log(const char* format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    xsdk_log_write("%s", line);
}

void probe_check(const char* name, int passed)
{
    xsdk_log_write("%s: %s", passed ? "PASS" : "FAIL", name);
    if (passed) {
        g_passed++;
    } else {
        g_failed++;
    }
}

void probe_checks_summary(void)
{
    xsdk_log_write("checks: %u passed, %u failed", (unsigned)g_passed, (unsigned)g_failed);
}

u32 probe_checks_failed(void)
{
    return g_failed;
}

u64 probe_time_us(void)
{
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (u64)now.tv_sec * 1000000u + (u64)now.tv_nsec / 1000u;
}

int probe_join(u32 thread, const char* who)
{
    const int64_t now = 0;
    const u64 start = probe_time_us();
    NTSTATUS status;
    if (thread == 0) {
        return 1;
    }
    for (;;) {
        status = NtWaitForSingleObjectEx(thread, USER_MODE, 0, &now);
        if (status != STATUS_TIMEOUT || probe_time_us() - start > 2000000) {
            break;
        }
        (void)xsdk_thread_sleep(1);
    }
    (void)NtClose(thread);
    if (status != STATUS_SUCCESS) {
        probe_log("%s: el hilo no termino tras %u us: 0x%08X", who, (unsigned)(probe_time_us() - start),
            (unsigned)status);
        return 0;
    }
    return 1;
}

void probe_sleep_ms(u32 milliseconds)
{
    (void)xsdk_thread_sleep(milliseconds);
}

static int compare_u32(const void* a, const void* b)
{
    const u32 x = *(const u32*)a;
    const u32 y = *(const u32*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static int compare_s32(const void* a, const void* b)
{
    const s32 x = *(const s32*)a;
    const s32 y = *(const s32*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

void probe_summarize(u32* values, u32 count, ProbeSummary* out)
{
    u64 total = 0;
    out->count = count;
    out->min = out->max = out->mean = out->p50 = out->p95 = out->p99 = 0;
    if (count == 0) {
        return;
    }
    qsort(values, count, sizeof values[0], compare_u32);
    for (u32 i = 0; i < count; i++) {
        total += values[i];
    }
    out->min = values[0];
    out->max = values[count - 1];
    out->mean = (u32)(total / count);
    out->p50 = values[(u64)(count - 1) * 50 / 100];
    out->p95 = values[(u64)(count - 1) * 95 / 100];
    out->p99 = values[(u64)(count - 1) * 99 / 100];
}

void probe_log_summary(const char* key, const ProbeSummary* summary, const char* unit)
{
    probe_log("%s: n=%u min=%u p50=%u media=%u p95=%u p99=%u max=%u unidad=%s", key, (unsigned)summary->count,
        (unsigned)summary->min, (unsigned)summary->p50, (unsigned)summary->mean, (unsigned)summary->p95,
        (unsigned)summary->p99, (unsigned)summary->max, unit);
}

s32 probe_median(s32* values, u32 count)
{
    if (count == 0) {
        return 0;
    }
    qsort(values, count, sizeof values[0], compare_s32);
    return values[(count - 1) / 2];
}

// plat_dxt.cpp pide memoria por la capa de plataforma; aquí es la del sistema.
void* plat_mem_alloc(u32 size)
{
    return malloc(size != 0 ? size : 1u);
}

void plat_mem_free(void* block)
{
    free(block);
}
