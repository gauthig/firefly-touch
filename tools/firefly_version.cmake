# Sets PROJECT_VER to "<device>-<major>.<minor>" (minor two digits), read from
# the same #defines the firmware prints, before project() (#140 review ARCH-7).
# It lands in the image's app description, where the laptop tool
# (tools/remote_flash.py), the device (components/fw_receiver) and the hub check
# it against the signed manifest: every panel builds to the same project name,
# so the manifest's role alone cannot show an image is for the right device.
#
#   firefly_project_ver(<device> <major header> <major macro> <minor header> <minor macro>)

function(_firefly_define out header macro)
    file(STRINGS "${header}" _lines REGEX "^#define[ \t]+${macro}[ \t]+[0-9]+")
    list(LENGTH _lines _n)
    if(NOT _n EQUAL 1)
        message(FATAL_ERROR "firefly_project_ver: expected one '#define ${macro} <n>' in ${header}, found ${_n}")
    endif()
    string(REGEX REPLACE "^#define[ \t]+${macro}[ \t]+([0-9]+).*$" "\\1" _v "${_lines}")
    # A version bump must re-run CMake, or the image keeps the old name and
    # remote_flash.py refuses it (seen 2026-12-28: v2.20 built as "-2.19").
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
    set(${out} "${_v}" PARENT_SCOPE)
endfunction()

function(firefly_project_ver device major_header major_macro minor_header minor_macro)
    _firefly_define(_major "${major_header}" "${major_macro}")
    _firefly_define(_minor "${minor_header}" "${minor_macro}")
    if(_minor LESS 10)
        set(_minor "0${_minor}")
    endif()
    set(PROJECT_VER "${device}-${_major}.${_minor}" PARENT_SCOPE)
    message(STATUS "firefly: PROJECT_VER ${device}-${_major}.${_minor}")
endfunction()
