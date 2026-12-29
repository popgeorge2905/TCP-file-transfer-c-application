cmake_minimum_required(VERSION 3.20)
project(proiectSO C)

set(CMAKE_C_STANDARD 99)

add_executable(server server.c common.h)

add_executable(client client_gui.c client_net.c client_net.h common.h
        server.c)
target_link_libraries(client ncurses)