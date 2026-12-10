file(GLOB POV_ASSET_SRCS "${CMAKE_CURRENT_LIST_DIR}/../assets/*/*_pov.cpp")

set(POV_ASSET_DIRS "")
foreach(asset_src IN LISTS POV_ASSET_SRCS)
    get_filename_component(asset_dir "${asset_src}" DIRECTORY)
    list(APPEND POV_ASSET_DIRS "${asset_dir}")
endforeach()
if(POV_ASSET_DIRS)
    list(REMOVE_DUPLICATES POV_ASSET_DIRS)
endif()

idf_component_register(
    SRCS "main.cpp" ${POV_ASSET_SRCS}
    INCLUDE_DIRS "." ${POV_ASSET_DIRS}
    REQUIRES pov_engine sk9822 web heap nvs_flash freertos
)