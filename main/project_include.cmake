# Keep the application identity independent of the firmware.bin output name.
# ESP-IDF loads this hook before configuring the application descriptor.
idf_build_set_property(PROJECT_NAME "shower_monitor")
