/*
 * PROJECT:     LiberNT Qualcomm display driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Registers of the Snapdragon 670 display processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define DPU_INTERRUPT_ENABLE        0x00010
#define DPU_INTERRUPT_STATUS        0x00014
#define DPU_INTERRUPT_CLEAR         0x00018
#define DPU_INTERRUPT_READ_POINTER0 0x00001000

/* Control path 0: which pipes the first mixer shows, and which registers take effect at the next frame */
#define DPU_CONTROL                 0x01000
#define DPU_CONTROL_LAYERS          0x00
#define DPU_LAYERS_BORDER           0x01000000
#define DPU_LAYERS_VIG0_MASK        0x00000007
#define DPU_LAYERS_DMA0_SHIFT       18
#define DPU_CONTROL_FLUSH           0x18
#define DPU_FLUSH_VIG0              0x00000001
#define DPU_FLUSH_MIXER0            0x00000040
#define DPU_FLUSH_DMA0              0x00000800
#define DPU_FLUSH_CONTROL           0x00020000

#define DPU_PIPE_VIG0               0x04000
#define DPU_PIPE_DMA0               0x24000
#define DPU_PIPE_SOURCE_SIZE        0x00
#define DPU_PIPE_IMAGE_SIZE         0x04
#define DPU_PIPE_SOURCE_POSITION    0x08
#define DPU_PIPE_OUTPUT_SIZE        0x0C
#define DPU_PIPE_OUTPUT_POSITION    0x10
#define DPU_PIPE_ADDRESS            0x14
#define DPU_PIPE_STRIDE             0x24
#define DPU_PIPE_FORMAT             0x30
#define DPU_PIPE_FORMAT_BGRA8888    0x000237FF
#define DPU_PIPE_UNPACK             0x34
#define DPU_PIPE_UNPACK_BGRA        0x03020001
#define DPU_PIPE_OPERATION          0x38
#define DPU_PIPE_FETCH              0x48
#define DPU_PIPE_FETCH_DEFAULT      0x00000087
#define DPU_PIPE_SHOWN_ADDRESS      0xA4

#define DPU_MIXER0                  0x44000
#define DPU_MIXER_BLEND(Stage)      (0x20 + (Stage) * 0x18)
#define DPU_MIXER_BLEND_ALPHA       0x04
#define DPU_BLEND_PIXEL_ALPHA       0x00000602
#define DPU_BLEND_ALPHA_OPAQUE      0x00FF0000

/* The panel holds its picture itself; with automatic refresh the processor sends it every frame */
#define DPU_PINGPONG0               0x70000
#define DPU_PINGPONG_REFRESH        0x30
#define DPU_PINGPONG_REFRESH_ENABLE 0x80000000

#define DPU_SIZE(Width, Height)     (((Height) << 16) | (Width))
