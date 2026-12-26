find_package(SQLite3 REQUIRED)
# CMake 4.3 renamed the imported target.
if(TARGET SQLite3::SQLite3)
  set(BTOS_SQLITE_TARGET SQLite3::SQLite3)
else()
  set(BTOS_SQLITE_TARGET SQLite::SQLite3)
endif()

add_library(btos_lib STATIC
  core/time.cpp
  core/event_log.cpp
  data/data.cpp
  data/btosd.cpp
  data/validate_synthetic.cpp
  exec/order_book.cpp
  exec/matching_engine.cpp
  portfolio/portfolio.cpp
  strategy/reference.cpp
  risk/risk.cpp
  opt/optimizer.cpp
  opt/advanced.cpp
  opt/validation.cpp
  opt/experiment_store.cpp
  analytics/metrics.cpp
  analytics/report.cpp
  plugin_registry.cpp
  engine.cpp
)
add_library(btos::lib ALIAS btos_lib)
set_target_properties(btos_lib PROPERTIES EXPORT_NAME lib)

target_include_directories(btos_lib PUBLIC
  $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
target_link_libraries(btos_lib
  PUBLIC Threads::Threads
  PRIVATE $<BUILD_INTERFACE:nlohmann_json::nlohmann_json>
          ${BTOS_SQLITE_TARGET}
          ${CMAKE_DL_LIBS}
          $<BUILD_INTERFACE:btos_warnings>
          $<BUILD_INTERFACE:btos_sanitizers>)
