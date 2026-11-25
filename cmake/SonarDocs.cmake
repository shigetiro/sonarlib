# SPDX-License-Identifier: GPL-3.0-or-later
# The documentation: the guides in docs/ and the API reference, which Doxygen reads from the public headers. The docs
# target writes them as HTML to <build>/docs/html, starting at index.html; it is there only where Doxygen 1.10 or newer
# is found, and is not part of the default build. Doxygen's dot draws include graphs where it is installed.
#
# Each warning Doxygen gives fails the target, and the api_docs test runs it (tests/CMakeLists.txt): a public name
# without its comment, a broken reference in a comment, or a link to a page that does not exist.

find_package(Doxygen 1.10 QUIET OPTIONAL_COMPONENTS dot)
if(NOT DOXYGEN_FOUND)
    return()
endif()

set(_sl_docs_inputs "${PROJECT_SOURCE_DIR}/docs" "${SONAR_GENERATED_INCLUDE_DIR}/sonar/version.h")
set(_sl_docs_strip "${PROJECT_SOURCE_DIR}" "${SONAR_GENERATED_INCLUDE_DIR}")
foreach(dir IN LISTS SONAR_PUBLIC_HEADER_DIRS)
    list(APPEND _sl_docs_inputs "${PROJECT_SOURCE_DIR}/${dir}/sonar")
    list(APPEND _sl_docs_strip "${PROJECT_SOURCE_DIR}/${dir}")
endforeach()

set(DOXYGEN_PROJECT_NAME sonarlib)
set(DOXYGEN_PROJECT_NUMBER "${PROJECT_VERSION}")
set(DOXYGEN_PROJECT_BRIEF "Native runtime library for ports of decompiled GameCube games")
set(DOXYGEN_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/docs")
set(DOXYGEN_GENERATE_LATEX NO)
set(DOXYGEN_QUIET YES)
set(DOXYGEN_WARN_AS_ERROR FAIL_ON_WARNINGS)
set(DOXYGEN_WARN_NO_PARAMDOC NO)
set(DOXYGEN_WARN_IF_INCOMPLETE_DOC NO)

# The headers are C, commented in prose: a comment's first sentence is its summary.
set(DOXYGEN_OPTIMIZE_OUTPUT_FOR_C YES)
set(DOXYGEN_JAVADOC_AUTOBRIEF YES)
set(DOXYGEN_TYPEDEF_HIDES_STRUCT YES)
set(DOXYGEN_SORT_MEMBER_DOCS NO)
set(DOXYGEN_DISTRIBUTE_GROUP_DOC YES)
set(DOXYGEN_FULL_PATH_NAMES YES)
set(DOXYGEN_STRIP_FROM_PATH ${_sl_docs_strip})
set(DOXYGEN_STRIP_FROM_INC_PATH ${_sl_docs_strip})
set(DOXYGEN_FILE_PATTERNS *.h *.md)
set(DOXYGEN_EXCLUDE_PATTERNS */sonar/base/* */sonar/dev/*)
set(DOXYGEN_RECURSIVE YES)
set(DOXYGEN_USE_MDFILE_AS_MAINPAGE "${PROJECT_SOURCE_DIR}/docs/README.md")
set(DOXYGEN_GENERATE_TREEVIEW YES)
set(DOXYGEN_SHOW_NAMESPACES NO)
set(DOXYGEN_EXTRACT_STATIC YES)

# The guides link to each other's sections by GitHub's heading anchors, so the same links work on GitHub.
set(DOXYGEN_MARKDOWN_ID_STYLE GITHUB)

# The headers' markers, as a C compiler on a platform without them sees them.
set(DOXYGEN_ENABLE_PREPROCESSING YES)
set(DOXYGEN_MACRO_EXPANSION YES)
set(DOXYGEN_EXPAND_ONLY_PREDEF YES)
set(DOXYGEN_SEARCH_INCLUDES NO)
set(DOXYGEN_PREDEFINED "SL_API=" "SL_DEV_API=" "SL_EXTERN_C_BEGIN=" "SL_EXTERN_C_END=" "SL_SIZE_INIT(T)="
    "SL_DEPRECATED(message)=" "SL_PRINTF_LIKE(fmt,args)=" "SL_ALIGNAS(n)=")

if(DOXYGEN_DOT_FOUND)
    set(DOXYGEN_HAVE_DOT YES)
    set(DOXYGEN_DOT_IMAGE_FORMAT svg)
    set(DOXYGEN_INCLUDE_GRAPH NO)
    set(DOXYGEN_INCLUDED_BY_GRAPH NO)
else()
    set(DOXYGEN_HAVE_DOT NO)
endif()

doxygen_add_docs(docs ${_sl_docs_inputs} WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    COMMENT "Writing the documentation to ${PROJECT_BINARY_DIR}/docs/html")
set(SONAR_DOXYFILE "${PROJECT_BINARY_DIR}/Doxyfile.docs")
