/*
 * PROJECT:     LiberNT
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private USER call that switches the rotation lock
 * COPYRIGHT:   Copyright 2026 LiberNT
 */
#pragma once

#ifdef __cplusplus
extern "C"
#endif
BOOL NTAPI NtUserSetAutoRotation(BOOL Enable);
