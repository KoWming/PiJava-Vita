#pragma once
#include <cstdint>
#include <string>

#ifndef J2ME_VITA_BUILD_FINGERPRINT
#define J2ME_VITA_BUILD_FINGERPRINT "not-recorded"
#endif

namespace vita_perf {

struct LaunchIdentity {
    uint64_t session_id=0, launch_id=0;
    std::string game_sha256;
    int logical_width=0, logical_height=0, speed_fps=0, filter_id=0;
    std::string build_fingerprint;
};

inline std::string session_line(uint64_t session_id,const std::string& build_fingerprint,int64_t mono_us) {
    return "VITAPERF schema=1 event=session session_id="+std::to_string(session_id)+
        " mono_us="+std::to_string(mono_us)+" build_fingerprint_kind=source_inputs build_fingerprint="+build_fingerprint;
}

inline std::string launch_line(const LaunchIdentity& identity,const char* stage,int64_t mono_us) {
    return "VITAPERF schema=1 event=launch session_id="+std::to_string(identity.session_id)+
        " launch_id="+std::to_string(identity.launch_id)+" mono_us="+std::to_string(mono_us)+" stage="+stage+
        " game_sha256="+identity.game_sha256+
        " logical_width="+std::to_string(identity.logical_width)+
        " logical_height="+std::to_string(identity.logical_height)+
        " speed_fps="+std::to_string(identity.speed_fps)+
        " filter_id="+std::to_string(identity.filter_id)+
        " build_fingerprint_kind=source_inputs build_fingerprint="+identity.build_fingerprint;
}

inline std::string stage_line(uint64_t session_id,uint64_t launch_id,const char* stage,int64_t mono_us) {
    return "VITAPERF schema=1 event=stage session_id="+std::to_string(session_id)+
        " launch_id="+std::to_string(launch_id)+" mono_us="+std::to_string(mono_us)+" stage="+stage;
}

} // namespace vita_perf
