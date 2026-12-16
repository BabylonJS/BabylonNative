# bgfx.cmake - bgfx building in cmake
# Written in 2017 by Joshua Brookover <joshua.al.brookover@gmail.com>
#
# To the extent possible under law, the author(s) have dedicated all copyright
# and related and neighboring rights to this software to the public domain
# worldwide. This software is distributed without any warranty.
#
# You should have received a copy of the CC0 Public Domain Dedication along with
# this software. If not, see <http://creativecommons.org/publicdomain/zero/1.0/>.

# Ensure the directory exists
if(NOT IS_DIRECTORY ${BIMG_DIR})
	message(SEND_ERROR "Could not load bimg, directory does not exist. ${BIMG_DIR}")
	return()
endif()

if(NOT ASTC_ENCODER_LIBRARIES)
    set(
        ASTC_ENCODER_SOURCES
        ${BIMG_DIR}/3rdparty/astc-encoder/astcenc-amalgamated.cpp #
        ${BIMG_DIR}/3rdparty/astc-encoder/source/astcenc_symbolic_physical.cpp #
    )
    file(
        GLOB_RECURSE #
        ASTC_ENCODER_HEADERS #
        ${BIMG_DIR}/3rdparty/astc-encoder/source/*.h #
    )
    list(APPEND ASTC_ENCODER_SOURCES ${ASTC_ENCODER_HEADERS})
    set(ASTC_ENCODER_INCLUDE_DIR ${BIMG_DIR}/3rdparty/astc-encoder/include)
endif()
