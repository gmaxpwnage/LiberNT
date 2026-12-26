/*
 * PROJECT:     LiberNT Qualcomm USB Glue Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Qualcomm SDM670 USB block definitions
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#pragma once

#include <ntddk.h>
#include <wdmguid.h>
#include <libernt/drivers/fdtdrv.h>

#define QCOM_DWC3_TAG                   '3wDQ'

/* Global clock controller */
#define GCC_CFG_NOC_USB3_PRIM_AXI       0x0502C
#define GCC_USB30_PRIM_RESET            0x0F000
#define GCC_USB30_PRIM_POWER            0x0F004
#define GCC_USB30_PRIM_MASTER           0x0F00C
#define GCC_USB30_PRIM_SLEEP            0x0F010
#define GCC_USB30_PRIM_MOCK_UTMI        0x0F014
#define GCC_USB30_PRIM_MASTER_SOURCE    0x0F018
#define GCC_USB30_PRIM_UTMI_SOURCE      0x0F030
#define GCC_QUSB2PHY_PRIM_RESET         0x12000
#define GCC_USB_PHY_CFG_AHB2PHY         0x6A004
#define GCC_AGGRE_USB3_PRIM_AXI         0x8201C
#define GCC_REGISTER_SPAN               0x82020

#define GCC_RESET_ASSERT                (1UL << 0)
#define GCC_CLOCK_ENABLE                (1UL << 0)
#define GCC_CLOCK_STATE_MASK            0xF0000000UL
#define GCC_CLOCK_STATE_ON              0x00000000UL
#define GCC_CLOCK_STATE_NOC_ON          0x20000000UL
#define GCC_POWER_COLLAPSE              (1UL << 0)
#define GCC_POWER_STATUS                0x4
#define GCC_POWER_STATUS_UP             (1UL << 16)

#define GCC_SOURCE_COMMAND              0x00
#define GCC_SOURCE_COMMAND_UPDATE       (1UL << 0)
#define GCC_SOURCE_CONFIG               0x04
#define GCC_SOURCE_M                    0x08
#define GCC_SOURCE_N                    0x0C
#define GCC_SOURCE_D                    0x10
#define GCC_SOURCE_CONFIG_MASK          0x0010371FUL
#define GCC_SOURCE_CXO                  (0UL << 8)
#define GCC_SOURCE_GPLL0                (1UL << 8)
#define GCC_SOURCE_DIVIDE_BY_1          1UL
#define GCC_SOURCE_DIVIDE_BY_4_5        8UL

/* QUSB2 v2 PHY */
#define QUSB2_PLL_ANALOG_CONTROLS_TWO   0x004
#define QUSB2_PLL_CMODE                 0x02C
#define QUSB2_PLL_DIGITAL_TIMERS_TWO    0x0B4
#define QUSB2_PLL_LOCK_DELAY            0x184
#define QUSB2_PLL_CLOCK_INVERTERS       0x18C
#define QUSB2_PLL_BIAS_CONTROL_1        0x194
#define QUSB2_PLL_BIAS_CONTROL_2        0x198
#define QUSB2_PLL_COMMON_STATUS_ONE     0x1A0
#define QUSB2_PLL_CORE_READY            (1UL << 0)
#define QUSB2_PWR_CTRL1                 0x210
#define QUSB2_PWR_CTRL1_POWER_DOWN      (1UL << 0)
#define QUSB2_PWR_CTRL1_CLAMP_N_EN      (1UL << 1)
#define QUSB2_PWR_CTRL1_VREF_TRIM       (1UL << 5)
#define QUSB2_PWR_CTRL2                 0x214
#define QUSB2_IMP_CTRL1                 0x220
#define QUSB2_IMP_CTRL2                 0x224
#define QUSB2_CHG_CTRL2                 0x23C
#define QUSB2_PORT_TUNE1                0x240
#define QUSB2_PORT_TUNE2                0x244
#define QUSB2_PORT_TUNE3                0x248
#define QUSB2_PORT_TUNE4                0x24C
#define QUSB2_PORT_TUNE5                0x250
#define QUSB2_REGISTER_SPAN             0x254

/* Wrapper around the DWC3 core */
#define QSCRATCH_GENERAL_CFG            0x08
#define QSCRATCH_PIPE_UTMI_CLK_SEL      (1UL << 0)
#define QSCRATCH_PIPE3_PHYSTATUS_SW     (1UL << 3)
#define QSCRATCH_PIPE_UTMI_CLK_DIS      (1UL << 8)
#define QSCRATCH_HS_PHY_CTRL            0x10
#define QSCRATCH_UTMI_OTG_VBUS_VALID    (1UL << 20)
#define QSCRATCH_SW_SESSVLD_SEL         (1UL << 28)
#define QSCRATCH_SS_PHY_CTRL            0x30
#define QSCRATCH_LANE0_PWR_PRESENT      (1UL << 24)
#define QSCRATCH_REGISTER_SPAN          0x34

#define DWC3_GCTL                       0xC110
#define DWC3_GCTL_PRTCAP_MASK           (3UL << 12)
#define DWC3_GCTL_PRTCAP_HOST           (1UL << 12)
#define DWC3_GSNPSID                    0xC120
#define DWC3_GUSB2PHYCFG                0xC200
#define DWC3_GUSB2PHYCFG_SUSPHY         (1UL << 6)
#define DWC3_GUSB2PHYCFG_ENBLSLPM       (1UL << 8)
#define DWC3_GUSB3PIPECTL               0xC2C0
#define DWC3_GUSB3PIPECTL_SUSPHY        (1UL << 17)
#define DWC3_REGISTER_SPAN              0xC300

#define QCOM_DWC3_FDO                   0x4F444651UL
#define QCOM_DWC3_PDO                   0x4F445051UL

typedef struct _QCOM_DWC3_EXTENSION
{
    ULONG Type;
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT PhysicalDevice;
    PDEVICE_OBJECT Child;
    struct _QCOM_DWC3_EXTENSION *Parent;
    BUS_INTERFACE_STANDARD BusInterface;
    BOOLEAN BusInterfaceValid;
    BOOLEAN ChildReported;
    ULONG64 CoreBase;
    ULONG CoreSize;
    ULONG CoreInterrupt;
    BOOLEAN CoreInterruptEdge;
} QCOM_DWC3_EXTENSION, *PQCOM_DWC3_EXTENSION;
