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

if(NOT ETC2_LIBRARIES)
    set(ETC2_SOURCES ${BIMG_DIR}/3rdparty/etcpak/etcpak-amalgamated.cpp)
    file(
        GLOB_RECURSE #
        ETC2_HEADERS #
        ${BIMG_DIR}/3rdparty/etcpak/**.hpp #
    )
    list(APPEND ETC2_SOURCES ${ETC2_HEADERS})
    set(ETC2_INCLUDE_DIR ${BIMG_DIR}/3rdparty)
endif()
