cmake_minimum_required(VERSION 3.20.0)

# Load Zephyr's build system from the workspace selected by the host script.
# Zephyr creates the app target and configures the board, SDK, and drivers.
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sensor_display)

target_sources(app PRIVATE
  src/main.c
  src/Pimoroni_Stick_Sensor.c
  src/se100_GPS_Compass.c
  src/app_settings.c
  src/elevation.c
  src/return_to_start.c
  src/tilt_compass.c
  src/trip.c
  src/walking.c
)
