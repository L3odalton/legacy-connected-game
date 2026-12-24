# nhllegacy_linux_resources(<target>): the files the .rc lists put into the Windows exe, as a table
# in the program (shared/app/linux/resources.h). The lists are the same ones.
function(nhllegacy_linux_resources target)
    set(names "")
    set(files "")
    foreach(list_file IN ITEMS branding/branding.rc.in modern-teams/logos.rc.in)
        set(source "${CMAKE_SOURCE_DIR}/shared/assets/${list_file}")
        get_filename_component(folder "${source}" DIRECTORY)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
        file(STRINGS "${source}" lines REGEX "RCDATA")
        foreach(line IN LISTS lines)
            if(NOT line MATCHES "^([A-Za-z0-9_]+)[ \t]+RCDATA[ \t]+\"@[A-Z_]+@/([^\"]+)\"")
                message(FATAL_ERROR "${source}: not understood: ${line}")
            endif()
            list(APPEND names "${CMAKE_MATCH_1}")
            list(APPEND files "${folder}/${CMAKE_MATCH_2}")
        endforeach()
    endforeach()
    foreach(set IN ITEMS "CARD|card-art/*.jpg" "BADGE|level-badges/*.png")
        string(REPLACE "|" ";" set "${set}")
        list(GET set 0 prefix)
        list(GET set 1 pattern)
        file(GLOB found CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/shared/assets/${pattern}")
        foreach(file IN LISTS found)
            get_filename_component(id "${file}" NAME_WE)
            string(TOUPPER "${prefix}_${id}" name)
            list(APPEND names "${name}")
            list(APPEND files "${file}")
        endforeach()
    endforeach()

    set(data "")
    set(table "")
    set(n 0)
    foreach(name file IN ZIP_LISTS names files)
        if(NOT EXISTS "${file}")
            message(FATAL_ERROR "Resource ${name}: no file ${file}")
        endif()
        string(APPEND data ".Ln${n}: .asciz \"${name}\"\n.balign 16\n.Lb${n}: .incbin \"${file}\"\n.Le${n}:\n")
        string(APPEND table ".quad .Ln${n}, .Lb${n}, .Le${n}\n")
        math(EXPR n "${n} + 1")
    endforeach()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/nhl_resources.S")
    file(CONFIGURE OUTPUT "${output}" @ONLY CONTENT ".section .rodata\n${data}
.section .data.rel.ro, \"aw\"
.globl nhl_resources
.type nhl_resources, @object
.balign 8
nhl_resources:
${table}.quad 0, 0, 0
.size nhl_resources, . - nhl_resources
.section .note.GNU-stack, \"\", @progbits
")
    set_source_files_properties("${output}" PROPERTIES OBJECT_DEPENDS "${files}")
    target_sources(${target} PRIVATE "${output}")
    message(STATUS "nhllegacy: ${n} resources")
endfunction()
