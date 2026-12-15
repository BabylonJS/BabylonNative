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

if(NOT NVTT_LIBRARIES)
    set(
        NVTT_SOURCES
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-amalgamated.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc6h-zohtwo.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode0.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode1.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode2.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode3.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode4.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode5.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode6.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt-bc7-mode7.cpp #
        ${BIMG_DIR}/3rdparty/nvtt/nvtt.cpp #
    )
    file(
        GLOB_RECURSE #
        NVTT_HEADERS #
        ${BIMG_DIR}/3rdparty/nvtt/**.h #
    )
    list(APPEND NVTT_SOURCES ${NVTT_HEADERS})
    set(NVTT_INCLUDE_DIR ${BIMG_DIR}/3rdparty/nvtt)
endif()
