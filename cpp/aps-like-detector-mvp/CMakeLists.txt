cmake_minimum_required(VERSION 3.16)
project(aps_like_detector_mvp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Werror)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)
find_package(geometry_msgs REQUIRED)
find_package(autoware_perception_msgs REQUIRED)
find_package(autoware_planning_msgs REQUIRED)
find_package(tf2 REQUIRED)
find_package(tf2_ros REQUIRED)
find_package(yaml-cpp REQUIRED)
find_package(nlohmann_json REQUIRED)

add_executable(aps-like-detector-mvp
  src/main.cpp
  src/detector_core.cpp
)

target_include_directories(aps-like-detector-mvp PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

ament_target_dependencies(aps-like-detector-mvp
  rclcpp
  std_msgs
  geometry_msgs
  autoware_perception_msgs
  autoware_planning_msgs
  tf2
  tf2_ros
)

target_link_libraries(aps-like-detector-mvp
  yaml-cpp
  nlohmann_json::nlohmann_json
)

install(TARGETS aps-like-detector-mvp
  RUNTIME DESTINATION bin
)
