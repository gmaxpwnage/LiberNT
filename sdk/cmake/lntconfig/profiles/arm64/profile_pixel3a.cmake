# PROJECT:     LiberNT build configuration
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Google Pixel 3a target profile
# COPYRIGHT:   Copyright 2026 LiberNT

set(LNTCONFIG_PROFILE_PACKAGES
    fwimport
    phone
    qcah4
    qcmodem
    qcomadreno
    qcomaudio
    qcombatt
    qcombtn
    qcomcam
    qcomcell
    qcomdpu
    qcomdwc3
    qcomflash
    qcomfp
    qcomfpengine
    qcomsensor
    qcomtouch
    qcomwlan)
set(LNTCONFIG_PROFILE_CONFIGS
    "PIXEL3A_SUPPORT:BOOL=ON"
    "NINTENDO_SWITCH_SUPPORT:BOOL=OFF"
    "APPLE_SILICON_SUPPORT:BOOL=OFF"
    "RPI_SUPPORT:BOOL=OFF"
    "RPI3_SUPPORT:BOOL=OFF"
    "RPI4_SUPPORT:BOOL=OFF"
    "RPI5_SUPPORT:BOOL=OFF")
