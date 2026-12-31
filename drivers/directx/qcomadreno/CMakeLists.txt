set(QCOM_ADRENO_FIRMWARE_DIR "" CACHE PATH "Directory holding a630_sqe.fw, a630_gmu.bin and a615_zap.mdt with its segments")

add_library(qcomadreno MODULE qcomadreno.c manager.c hfi.c memory.c protect.c clock.c queue.c engine.c client.c qcomadreno.rc)
set_module_type(qcomadreno kernelmodedriver)
target_link_libraries(qcomadreno fdtdrv ${PSEH_LIB})
add_importlibs(qcomadreno ntoskrnl hal)
add_cd_file(TARGET qcomadreno DESTINATION libernt/system32/drivers FOR all)
add_driver_inf(qcomadreno qcomadreno.inf)

if(QCOM_ADRENO_FIRMWARE_DIR)
    message(WARNING "QCOM_ADRENO_FIRMWARE_DIR is set: images of this build hold files that belong to others. Never share them. Without it, fwimport.exe copies the files from the phone itself.")
    file(GLOB _qcom_adreno_firmware ${QCOM_ADRENO_FIRMWARE_DIR}/a630_sqe.fw ${QCOM_ADRENO_FIRMWARE_DIR}/a630_gmu.bin
         ${QCOM_ADRENO_FIRMWARE_DIR}/a615_zap.mdt ${QCOM_ADRENO_FIRMWARE_DIR}/a615_zap.b*)
    foreach(_qcom_adreno_file ${_qcom_adreno_firmware})
        add_cd_file(FILE ${_qcom_adreno_file} DESTINATION libernt/system32/drivers/qcom NO_CAB FOR all)
    endforeach()
endif()
