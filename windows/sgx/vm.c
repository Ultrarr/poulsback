// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* The Linux driver's address spaces and what only WDDM asks of them: an allocation keeps its
 * address while its pages come and go. */
#include "../../kernel/memory/poulsback_vm.c"
#include "vm.h"

bool sgx_vm_replace(struct poulsback_vm *vm, const struct drm_mm_node *node,
                    struct page *const *pages, bool snooped)
{
    const u32 count = (u32)(node->size >> PAGE_SHIFT),
              bits = snooped ? POULSBACK_VM_PTE_SNOOPED : 0;
    bool changed = false, ok = true;
    u32 run;

    mutex_lock(&vm->lock);
    for (u32 i = 0; i < count && ok; i += run) {
        const u64 va = node->start + ((u64)i << PAGE_SHIFT);
        const u32 slot = poulsback_vm_pte_index(va);
        u32 *at = &table_words(vm->tables[poulsback_vm_pde_index(va)])[slot], words[VM_RUN_WORDS];

        /* a run ends with its cache line, so with its table too */
        run = min(count - i, VM_RUN_WORDS - slot % VM_RUN_WORDS);
        for (u32 j = 0; j < run && ok; j++)
            ok = !poulsback_vm_pte(page_to_phys(pages[i + j]), bits, &words[j]);
        if (!ok || !memcmp(at, words, run * sizeof(*at)))
            continue;
        ok = vm_store_run(vm, at, run, words);
        changed = true;
    }
    if (changed && vm_invalidate(vm))
        ok = false;
    mutex_unlock(&vm->lock);
    return ok;
}
