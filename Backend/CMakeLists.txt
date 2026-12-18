add_executable(UAV_Backend src/main.cpp)
target_link_libraries(UAV_Backend PRIVATE
                        UAV_Common 
                        mavlink_headers
                        garuda_warnings
                    )
