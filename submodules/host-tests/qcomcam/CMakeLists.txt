host_c_test(NAME qcomcam.autofocus SOURCE t_autofocus.c)
host_c_test(NAME qcomcam.focus SOURCE t_focus.c)
host_c_test(NAME qcomcam.convert SOURCE t_convert.c)
host_c_test(NAME qcomcam.flash SOURCE t_qcomflash.c SOURCES ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/drivers/fdtdrv/fdtnode.c)
