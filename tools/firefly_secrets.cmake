# One local secrets file for every project (#148).
#
# secrets.local.defaults, at the repo root and never committed, holds this
# coach's network key, passwords and device addresses. Include this file before
# project() and call firefly_secrets(). It:
#   - appends the secrets file to SDKCONFIG_DEFAULTS, so a new or regenerated
#     sdkconfig gets the real values;
#   - rewrites those settings in an existing sdkconfig (tools/apply_secrets.py),
#     so the secrets file always wins and a build folder is disposable;
#   - stops a local build that has no secrets file, because it would carry the
#     public TEST-ONLY key and the device would go deaf. CI, and a deliberate
#     test build, pass -DFIREFLY_ALLOW_TEST_KEY=ON.
# Nothing here prints a value.

get_filename_component(FIREFLY_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(FIREFLY_SECRETS_FILE "${FIREFLY_REPO_ROOT}/secrets.local.defaults")
option(FIREFLY_ALLOW_TEST_KEY "Build without secrets.local.defaults (public TEST-ONLY key)" OFF)

function(firefly_secrets)
    if(NOT EXISTS "${FIREFLY_SECRETS_FILE}")
        if(FIREFLY_ALLOW_TEST_KEY)
            message(WARNING "firefly secrets: no secrets.local.defaults -- this build carries the "
                            "public TEST-ONLY key and cannot talk to a real coach's devices")
            return()
        endif()
        message(FATAL_ERROR
            "firefly secrets: ${FIREFLY_SECRETS_FILE} is missing.\n"
            "Copy secrets.example.defaults to secrets.local.defaults and fill in your own key, "
            "passwords and addresses (README.md -> Your coach's secrets), or restore it from your "
            "password manager. For a deliberate test build, add -DFIREFLY_ALLOW_TEST_KEY=ON.")
    endif()

    # An existing sdkconfig: correct the secret settings in place. apply_secrets.py
    # also writes this project's share of the secrets for a new sdkconfig (only the
    # settings it declares: IDF warns about the rest, and prints their values).
    set(filtered "${CMAKE_BINARY_DIR}/firefly_secrets.defaults")
    if(DEFINED SDKCONFIG)
        get_filename_component(cfg "${SDKCONFIG}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    else()
        set(cfg "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig")
    endif()
    if(DEFINED PYTHON)
        set(py "${PYTHON}")
    else()
        find_program(py NAMES python3 python REQUIRED)
    endif()
    execute_process(
        COMMAND "${py}" "${FIREFLY_REPO_ROOT}/tools/apply_secrets.py"
                --secrets "${FIREFLY_SECRETS_FILE}" --sdkconfig "${cfg}"
                --kconfig "${CMAKE_CURRENT_SOURCE_DIR}/main/Kconfig.projbuild" --filtered "${filtered}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "firefly secrets: apply_secrets.py failed: ${err}")
    endif()
    message(STATUS "${out}")

    # A new sdkconfig: this project's secrets last, over the committed defaults.
    if(NOT DEFINED SDKCONFIG_DEFAULTS)
        set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
    endif()
    list(APPEND SDKCONFIG_DEFAULTS "${filtered}")
    set(SDKCONFIG_DEFAULTS "${SDKCONFIG_DEFAULTS}" PARENT_SCOPE)
    # A changed secrets file re-runs CMake, so the build follows it.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FIREFLY_SECRETS_FILE}")
endfunction()
