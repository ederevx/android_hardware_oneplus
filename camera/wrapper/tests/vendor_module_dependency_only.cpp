/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
extern "C" __attribute__((visibility("default"))) void* DependencyAnchor;

extern "C" __attribute__((visibility("default"))) void* TouchDependency() {
    return DependencyAnchor;
}
