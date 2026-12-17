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

if(NOT EDTAA3_LIBRARIES)
    set(EDTAA3_SOURCES ${BIMG_DIR}/3rdparty/edtaa3/edtaa3-amalgamated.cpp)
    file(
        GLOB_RECURSE #
        EDTAA3_HEADERS #
        ${BIMG_DIR}/3rdparty/edtaa3/**.h #
    )
    list(APPEND EDTAA3_SOURCES ${EDTAA3_HEADERS})
    set(EDTAA3_INCLUDE_DIR ${BIMG_DIR}/3rdparty)
endif()
