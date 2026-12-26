/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
#ifndef SGX_VM_H
#define SGX_VM_H
#include "poulsback_vm.h"
/* NODE's address then shows PAGES. false: the core may still read the old ones. */
bool sgx_vm_replace(struct poulsback_vm *vm, const struct drm_mm_node *node,
                    struct page *const *pages, bool snooped);
#endif
