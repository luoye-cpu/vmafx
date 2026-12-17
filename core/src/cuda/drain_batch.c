/**
 *  Copyright 2026 Lusoris
 *  SPDX-License-Identifier: EUPL-1.2
 *
 *  CUDA fence-batching helpers (T-GPU-OPT-1, ADR-0242).
 *
 *  See ``drain_batch.h`` for the contract. This TU owns the
 *  thread-local registration list; the flush consumes it without a
 *  wait, so every collect() runs its own cuStreamSynchronize.
 */

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>

#include "common.h"
#include "cuda_helper.cuh"
#include "drain_batch.h"
#include "kernel_template.h"

/* NOLINTBEGIN(modernize-use-nullptr): C translation unit. The fork builds C as
 * C23, where clang-tidy also proposes the `nullptr` keyword, but this is a C
 * translation unit whose sources spell the null pointer constant `NULL` and
 * MSVC's documented /std:clatest C23 feature set does not include `nullptr`
 * while the required Windows build compiles this TU with cl.exe. ADR-1138. */

/* Per-thread drain batch.
 *
 * - ``open``       : the engine entered submit-all mode.
 * - ``n``          : number of registered entries in this batch.
 * - ``finished[]`` : registered CUevent (lifecycle->finished or raw
 *                    legacy s->finished) waited on as a group.
 * - ``flags[]``    : pointer to the bool the extractor's collect()
 *                    polls to decide whether to skip its sync. For
 *                    template-based extractors this is
 *                    ``&lc->drained``; for legacy extractors it is
 *                    a per-state ``s->drained`` field.
 * - ``drain_str``  : retired; always NULL. The flush does not wait:
 *                    every collect() runs its private
 *                    cuStreamSynchronize. The field remains so
 *                    ``thread_destroy`` keeps its shape.
 *
 * The library's GPU dispatch loop is single-threaded
 * (``read_pictures_extractor_loop`` runs serially for GPU paths —
 * the ``thread_pool`` only parallelises CPU extractors), so a TLS
 * batch matches the actual call graph 1:1. */
typedef struct DrainBatchTls {
    /* Owning engine state. The batch is thread-local (ADR-0242) but two
     * VmafContexts can share one OS thread: without an owner check, context
     * B's flush would wait on context A's CUevents and write through A's
     * ``bool *`` flags after A was closed. Registration is refused for a
     * foreign owner, and open()/thread_destroy() re-claim / clear it.
     * docs/state.md T-UPSTREAM-1305-CUDA-DRAIN-BATCH-THREAD-GLOBAL-2026-09-03. */
    const VmafCudaState *owner;
    bool open;
    unsigned n;
    CUevent finished[VMAF_CUDA_DRAIN_BATCH_MAX];
    bool *flags[VMAF_CUDA_DRAIN_BATCH_MAX];
    CUstream drain_str;
} DrainBatchTls;

static _Thread_local DrainBatchTls g_drain_batch;

void vmaf_cuda_drain_batch_open(const VmafCudaState *cu_state)
{
    if (g_drain_batch.owner != cu_state) {
        /* A different engine (or the first one on this thread) is taking the
         * batch over. Any entries left by the previous owner refer to events
         * and flags whose lifetime we cannot vouch for, so drop them rather
         * than wait on them. The previous owner's own close()/destroy() has
         * already released the objects themselves. */
        g_drain_batch.n = 0;
        g_drain_batch.owner = cu_state;
    }
    if (g_drain_batch.open) {
        return;
    }
    g_drain_batch.open = true;
    g_drain_batch.n = 0;
}

/* Shared registration body — both public entry points (lifecycle
 * and raw event+flag) feed into this. ``finished`` may be NULL only
 * if the caller has chosen not to wait on the event in this batch
 * (currently never — both call sites pass real events); the wait
 * step skips NULLs anyway as a defensive belt-and-braces guard. */
static int drain_batch_register_raw(CUevent finished, bool *drained_flag)
{
    if (!g_drain_batch.open) {
        /* No batch in progress — leave behaviour unchanged so the
         * extractor's own collect_wait does the per-stream sync. */
        return 0;
    }
    if (g_drain_batch.n >= VMAF_CUDA_DRAIN_BATCH_MAX) {
        /* Static cap reached — silently degrade to per-stream sync
         * for this entry. ADR-0242 § Failure mode. */
        return -ENOSPC;
    }
    g_drain_batch.finished[g_drain_batch.n] = finished;
    g_drain_batch.flags[g_drain_batch.n] = drained_flag;
    g_drain_batch.n++;
    return 0;
}

int vmaf_cuda_drain_batch_register(VmafCudaKernelLifecycle *lc)
{
    if (lc == NULL) {
        return -EINVAL;
    }
    return drain_batch_register_raw(lc->finished, &lc->drained);
}

int vmaf_cuda_drain_batch_register_event(CUevent finished, bool *drained_out)
{
    if (drained_out == NULL) {
        return -EINVAL;
    }
    return drain_batch_register_raw(finished, drained_out);
}

/* The per-thread drain stream (``drain_str``) is retired: flush waits on
 * each registered event host-side (see ``vmaf_cuda_drain_batch_flush``),
 * so no shared channel stream is created any more. The field remains for
 * ``vmaf_cuda_drain_batch_thread_destroy`` compatibility and is always
 * NULL. */

int vmaf_cuda_drain_batch_flush(VmafCudaState *cu_state)
{
    if (cu_state == NULL) {
        return -EINVAL;
    }
    if (g_drain_batch.owner != NULL && g_drain_batch.owner != cu_state) {
        /* Another engine owns this thread's batch — never wait on its events. */
        return 0;
    }
    if (!g_drain_batch.open || g_drain_batch.n == 0U) {
        return 0;
    }

    /* Power-of-10 §5: invariants on the batch table at flush entry. */
    assert(g_drain_batch.n <= VMAF_CUDA_DRAIN_BATCH_MAX);
    assert(cu_state->f != NULL);

    /* The batched-wait optimization is retired: entries are consumed
     * without a wait, and no ``drained`` flag is set, so every
     * collect() falls back to its private cuStreamSynchronize, which
     * is the wait the readback's correctness rests on.
     *
     * Why: the retired flush waited the registered ``finished`` events
     * (first via cuStreamWaitEvent on a shared drain stream, then via
     * cuEventSynchronize). Those events are RE-RECORDED every frame
     * (kernel_template.h submit_post_record), and on Windows WDDM a
     * host wait on such a re-recorded event regularly completed before
     * the readback the latest record fences. With ``drained`` set, the
     * collect() skipped its own cuStreamSynchronize and read the
     * previous frame's pinned results: test_cuda_init_upload_order
     * scores frame 1 with frame 0's numbers, deterministically, in
     * single quiet runs as well as under load. The per-stream
     * cuStreamSynchronize in collect() has no such window. */
    g_drain_batch.n = 0;
    return 0;
}

void vmaf_cuda_drain_batch_close(void)
{
    g_drain_batch.open = false;
    g_drain_batch.n = 0;
    /* Note: per-entry ``drained`` flags are reset lazily by each
     * extractor's collect() — see kernel_template.h
     * ``vmaf_cuda_kernel_collect_wait`` and the legacy collect()
     * paths in integer_motion/adm/vif_cuda.c. */
}

unsigned vmaf_cuda_drain_batch_pending(void)
{
    return g_drain_batch.n;
}

int vmaf_cuda_drain_batch_thread_destroy(VmafCudaState *cu_state)
{
    /* ADR-1336: stream quiescence is the fallible phase; ownership commits below. */
    if (g_drain_batch.owner != NULL && g_drain_batch.owner != cu_state)
        return 0;
    if (g_drain_batch.drain_str != NULL) {
        if (cu_state == NULL)
            return -EINVAL;
        const int err = vmaf_cuda_stream_destroy(cu_state, &g_drain_batch.drain_str, true);
        if (err)
            return err;
    }

    /* Only clear registrations after stream quiescence. Until then their
     * events and drained flags remain owned by the still-live extractors. */
    g_drain_batch.n = 0;
    g_drain_batch.open = false;
    g_drain_batch.owner = NULL;
    return 0;
}

/* NOLINTEND(modernize-use-nullptr) */
