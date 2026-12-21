# The plan pins one ESP-IDF version; other versions are untested.
# Include after project.cmake, which defines IDF_VERSION_MAJOR/MINOR/PATCH.
set(ALZAK_IDF_VERSION "6.1.1")
set(_alzak_found_idf "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}")
if(NOT _alzak_found_idf STREQUAL ALZAK_IDF_VERSION)
    message(FATAL_ERROR
        "Alzak firmware is pinned to ESP-IDF v${ALZAK_IDF_VERSION}, found v${_alzak_found_idf}.\n"
        "Run: source ~/.espressif/tools/activate_idf_v${ALZAK_IDF_VERSION}.sh")
endif()
