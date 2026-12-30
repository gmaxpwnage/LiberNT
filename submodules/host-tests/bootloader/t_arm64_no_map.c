/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Verifies that the ARM64 loader leaves no-map memory of the device tree out of the physical alias
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned char BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef unsigned long long ULONGLONG, *PULONGLONG;
#define VOID void
#define TRUE 1
#define FALSE 0
#define _In_
#define _Out_
#define MM_PAGE_SIZE 0x1000
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define FDT_NO_NODE 0xFFFFFFFFU
#define ARM64_PHYS_MAP_BASE 0xFFFFFC0000000000ULL

typedef struct { ULONGLONG Address, Size; BOOLEAN NoMap, Reusable; } REGION;
typedef struct { int Unused; } FDT;
static const REGION *Regions;
static ULONG RegionCount;
static BOOLEAN HaveTree = TRUE;

static const VOID *Arm64FirmwareDeviceTree(PULONG Size) { *Size = 1; return HaveTree ? &RegionCount : NULL; }
static BOOLEAN FdtOpen(const VOID *Tree, ULONG Size, FDT *Fdt) { (void)Tree; (void)Size; (void)Fdt; return TRUE; }
static BOOLEAN FdtFindNode(const FDT *Fdt, const char *Path, PULONG Node, PULONG Parent)
{
    (void)Fdt; (void)Parent;
    *Node = 1000;
    return !strcmp(Path, "/reserved-memory");
}
static ULONG FdtFirstChild(const FDT *Fdt, ULONG Node) { (void)Fdt; (void)Node; return RegionCount ? 0 : FDT_NO_NODE; }
static ULONG FdtNextSibling(const FDT *Fdt, ULONG Node) { (void)Fdt; return Node + 1 < RegionCount ? Node + 1 : FDT_NO_NODE; }
static const VOID *FdtGetProperty(const FDT *Fdt, ULONG Node, const char *Name, PULONG Length)
{
    (void)Fdt;
    *Length = 0;
    if (!strcmp(Name, "no-map"))
        return Regions[Node].NoMap ? "" : NULL;
    return !strcmp(Name, "reusable") && Regions[Node].Reusable ? "" : NULL;
}
static BOOLEAN FdtReadReg(const FDT *Fdt, ULONG Node, ULONG Parent, ULONG Index, PULONGLONG Address, PULONGLONG Size)
{
    (void)Fdt; (void)Parent;
    *Address = Regions[Node].Address;
    *Size = Regions[Node].Size;
    return Index == 0;
}

typedef enum { Arm64MappingIdentity, Arm64MappingKernel, Arm64MappingPhysicalAlias } ARM64_MAPPING_TARGET;
typedef struct { ULONGLONG Start[32], Size[32]; ULONG Count; } ARM64_MAPPING_PLAN, *PARM64_MAPPING_PLAN;
static int Failures;
#define CHECK(e) do { if (!(e)) { printf("FAIL line %d: %s\n", __LINE__, #e); Failures++; } } while (0)

static BOOLEAN Arm64MappingPlanAddMapping(PARM64_MAPPING_PLAN Plan, ARM64_MAPPING_TARGET Target, ULONGLONG Virtual,
                                          ULONGLONG Physical, ULONGLONG Size, ULONGLONG Attributes, BOOLEAN TableOnly)
{
    CHECK(Target == Arm64MappingPhysicalAlias && Virtual == (ARM64_PHYS_MAP_BASE | Physical));
    CHECK(Attributes == 7 && !TableOnly);
    if (!Size)
        return TRUE;
    if (Plan->Count == 32)
        return FALSE;
    Plan->Start[Plan->Count] = Physical;
    Plan->Size[Plan->Count++] = Size;
    return TRUE;
}

#include "arm64_no_map_find.h"
#include "arm64_no_map_alias.h"

static BOOLEAN Mapped(const ARM64_MAPPING_PLAN *Plan, ULONGLONG Address)
{
    ULONG Index, Hits = 0;

    for (Index = 0; Index < Plan->Count; Index++)
        Hits += Address >= Plan->Start[Index] && Address - Plan->Start[Index] < Plan->Size[Index];
    CHECK(Hits < 2);
    return Hits != 0;
}

int main(void)
{
    /* Out of order, touching and overlapping on purpose */
    static const REGION Phone[] =
    {
        { 0x9e400000, 0x1400000, TRUE, FALSE }, { 0x85700000, 0x600000, TRUE, FALSE },
        { 0x85e00000, 0x100000, TRUE, FALSE }, { 0x85fc0000, 0x2f40000, TRUE, FALSE },
        { 0x86000000, 0x1000, TRUE, FALSE }, { 0x9c000000, 0x2400000, FALSE, FALSE },
        { 0xa0000000, 0x100000, TRUE, TRUE }, { 0xa1c10800, 0x10, TRUE, FALSE },
        { 0xb0000000, 0, TRUE, FALSE }, { ~0ULL - 0xfff, 0x2000, TRUE, FALSE },
    };
    const ULONGLONG Start = 0x80000000, End = 0x100000000ULL;
    ARM64_MAPPING_PLAN Plan = { 0 };
    ULONGLONG Address, First, Last;
    ULONG Index;

    Regions = Phone;
    RegionCount = sizeof(Phone) / sizeof(Phone[0]);
    CHECK(Arm64MappingPlanAddAlias(&Plan, Start, End - Start, 7));
    for (Address = Start; Address < End; Address += MM_PAGE_SIZE)
    {
        BOOLEAN Hole = FALSE;

        for (Index = 0; Index < RegionCount; Index++)
        {
            First = Phone[Index].Address;
            Last = First + Phone[Index].Size;
            if (Phone[Index].NoMap && !Phone[Index].Reusable && Last > First && First < Address + MM_PAGE_SIZE && Last > Address)
                Hole = TRUE;
        }
        if (Mapped(&Plan, Address) == Hole)
        {
            printf("FAIL page %llx\n", Address);
            Failures++;
            break;
        }
    }

    memset(&Plan, 0, sizeof(Plan));
    CHECK(Arm64MappingPlanAddAlias(&Plan, 0x86d00000, 0x100000, 7) && Plan.Count == 0);
    CHECK(Arm64MappingPlanAddAlias(&Plan, 0x88e00000, 0x200000, 7) && Plan.Count == 1);
    CHECK(Plan.Start[0] == 0x88f00000 && Plan.Size[0] == 0x100000);

    memset(&Plan, 0, sizeof(Plan));
    HaveTree = FALSE;
    CHECK(Arm64MappingPlanAddAlias(&Plan, Start, End - Start, 7) && Plan.Count == 1 && Plan.Size[0] == End - Start);
    HaveTree = TRUE;
    RegionCount = 0;
    memset(&Plan, 0, sizeof(Plan));
    CHECK(Arm64MappingPlanAddAlias(&Plan, Start, End - Start, 7) && Plan.Count == 1 && Plan.Size[0] == End - Start);

    printf("%s\n", Failures ? "failed" : "passed");
    return Failures != 0;
}
