set(QCOM_MODEM_FIRMWARE_DIR "" CACHE PATH "Directory holding the modem and Wi-Fi firmware of a Qualcomm phone and copies of its modem storage areas")
set(QCOM_SENSOR_SETTINGS_DIR "" CACHE PATH "Directory holding the sensor settings of a Qualcomm phone, from the folder sensors of its persist partition")

add_library(qcmodem MODULE qcmodem.c hardware.c files.c thread.c cellio.c start.c link.c router.c services.c wlanfw.c image.c audio.c playback.c soundio.c
    i2c.c powerchip.c sound.c rpc.c sensors.c sensorio.c ipa.c ipalink.c cell.c qcmodem.rc)
set_module_type(qcmodem kernelmodedriver)
target_link_libraries(qcmodem fdtdrv)
add_importlibs(qcmodem ntoskrnl hal)
add_cd_file(TARGET qcmodem DESTINATION libernt/system32/drivers FOR all)
add_driver_inf(qcmodem qcmodem.inf)

if(QCOM_MODEM_FIRMWARE_DIR)
    message(WARNING "QCOM_MODEM_FIRMWARE_DIR is set: images of this build hold files that belong to others, and the identity of one phone. Never share them. Without it, fwimport.exe copies the files from the phone itself.")
    file(GLOB _qcom_modem_firmware ${QCOM_MODEM_FIRMWARE_DIR}/mba.mbn ${QCOM_MODEM_FIRMWARE_DIR}/modem* ${QCOM_MODEM_FIRMWARE_DIR}/version.cfg
         ${QCOM_MODEM_FIRMWARE_DIR}/ipa_fws.* ${QCOM_MODEM_FIRMWARE_DIR}/adsp.*
         ${QCOM_MODEM_FIRMWARE_DIR}/wlanmdsp.mbn ${QCOM_MODEM_FIRMWARE_DIR}/bdwlan.bin)
    foreach(_qcom_modem_file ${_qcom_modem_firmware})
        add_cd_file(FILE ${_qcom_modem_file} DESTINATION libernt/system32/drivers/qcom/modem NO_CAB FOR all)
    endforeach()
endif()

if(QCOM_SENSOR_SETTINGS_DIR)
    message(WARNING "QCOM_SENSOR_SETTINGS_DIR is set: images of this build hold files that belong to others, and the calibration of one phone. Never share them. Without it, fwimport.exe copies the files from the phone itself.")
    file(GLOB _qcom_sensor_settings LIST_DIRECTORIES false ${QCOM_SENSOR_SETTINGS_DIR}/*)
    foreach(_qcom_sensor_file ${_qcom_sensor_settings})
        add_cd_file(FILE ${_qcom_sensor_file} DESTINATION libernt/system32/drivers/qcom/sensors NO_CAB FOR all)
    endforeach()
    file(GLOB _qcom_sensor_settings LIST_DIRECTORIES false ${QCOM_SENSOR_SETTINGS_DIR}/registry/*)
    foreach(_qcom_sensor_file ${_qcom_sensor_settings})
        add_cd_file(FILE ${_qcom_sensor_file} DESTINATION libernt/system32/drivers/qcom/sensors/registry NO_CAB FOR all)
    endforeach()
endif()
