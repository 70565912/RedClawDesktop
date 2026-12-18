add_library(redclaw_net STATIC
  src/sdk_peer.cpp
  src/ice_candidate_diagnostics.cpp
  src/ice_udp_mapping.cpp
  src/video_frame_transport.cpp
  src/video_rtp.cpp
  src/navigation_thumbnail_transport.cpp
  src/sent_video_frame_metadata.cpp
  src/media_transport_feedback.cpp
  src/media_congestion_controller.cpp
  src/media_pacing_budget.cpp
  src/media_pacer_wait.cpp
  src/desktop_media_send_pacer.cpp
  src/media_frame_trace.cpp
  src/receiver_stream_policy.cpp
)

find_package(OpenSSL REQUIRED)

target_include_directories(redclaw_net
  PUBLIC 
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(redclaw_net
  PUBLIC
    redclaw_security
  PRIVATE RedClawP2P::p2p OpenSSL::Crypto
)

if(WIN32)
  target_link_libraries(redclaw_net PUBLIC ws2_32)
endif()

target_compile_features(redclaw_net PUBLIC cxx_std_20)
redclaw_apply_warnings(redclaw_net)
