# Little CMS is discovered for the target platform rather than fetched at configure time.
find_path(LittleCMS2_INCLUDE_DIR NAMES lcms2.h)
find_library(LittleCMS2_LIBRARY NAMES lcms2 liblcms2)
include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LittleCMS2 REQUIRED_VARS LittleCMS2_LIBRARY LittleCMS2_INCLUDE_DIR)
if(LittleCMS2_FOUND AND NOT TARGET LittleCMS2::LittleCMS2)
    add_library(LittleCMS2::LittleCMS2 UNKNOWN IMPORTED)
    set_target_properties(LittleCMS2::LittleCMS2 PROPERTIES
        IMPORTED_LOCATION "${LittleCMS2_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LittleCMS2_INCLUDE_DIR}")
endif()
mark_as_advanced(LittleCMS2_INCLUDE_DIR LittleCMS2_LIBRARY)
