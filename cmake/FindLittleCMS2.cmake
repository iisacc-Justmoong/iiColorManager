# Prefer a package target when available: Windows DLL packages expose both
# the import library and the runtime DLL through their imported target.
find_package(lcms2 CONFIG QUIET)
if(TARGET lcms2::lcms2)
    if(NOT TARGET LittleCMS2::LittleCMS2)
        add_library(LittleCMS2::LittleCMS2 INTERFACE IMPORTED)
        set_property(TARGET LittleCMS2::LittleCMS2 PROPERTY INTERFACE_LINK_LIBRARIES lcms2::lcms2)
    endif()
    set(LittleCMS2_FOUND TRUE)
    return()
endif()
# Fall back to discovery for platforms without a Little CMS config package.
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
