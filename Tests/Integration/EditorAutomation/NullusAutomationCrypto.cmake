# Standalone helper for the EditorAutomation test project, which builds outside
# the main tree and therefore cannot reuse the engine's NLS_Crypto target.
#
# Sources are resolved through the shared third-party manifest so the automation
# build never hardcodes a library path that may have moved.
get_filename_component(NLS_TP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../ThirdParty" ABSOLUTE)
include("${CMAKE_CURRENT_LIST_DIR}/../../../Tools/CMake/NullusThirdParty.cmake")

nls_third_party_dir(monocypher NLS_TP_MONOCYPHER_DIR)

add_library(NullusAutomationCrypto STATIC
  "${NLS_TP_MONOCYPHER_DIR}/monocypher.c"
  "${NLS_TP_MONOCYPHER_DIR}/monocypher-ed25519.c")
target_include_directories(NullusAutomationCrypto PUBLIC "${NLS_TP_MONOCYPHER_DIR}")
set_target_properties(NullusAutomationCrypto PROPERTIES POSITION_INDEPENDENT_CODE ON)
