#
#  src/tools/milkymcp/CMakeLists.txt
#
#  Copyright 2026 hngt
#
#  This file is part of Milkytracker.
#
#  Milkytracker is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 3 of the License, or
#  (at your option) any later version.
#
#  Milkytracker is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with Milkytracker.  If not, see <http://www.gnu.org/licenses/>.
#

add_executable(milkymcp
    milkymcp.cpp
    Json.cpp
    SongModel.cpp
    # effect/volume column conversion shared with the pattern editor
    ${PROJECT_SOURCE_DIR}/src/tracker/PatternTools.cpp
)

target_include_directories(milkymcp
    PRIVATE
        ${PROJECT_BINARY_DIR}/src/tracker
)

target_link_libraries(milkymcp
    PRIVATE
        commandlib
)

install(TARGETS milkymcp
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# End-to-end test: make check-milkymcp
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_custom_target(check-milkymcp
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_milkymcp.py
                $<TARGET_FILE:milkymcp> ${PROJECT_SOURCE_DIR}/resources/music
        DEPENDS milkymcp
        COMMENT "Running milkymcp end-to-end test"
    )
endif()
