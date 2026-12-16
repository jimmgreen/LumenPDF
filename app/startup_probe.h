#pragma once
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <chrono>

namespace lpdf::startup {
// UI-thread smoke probe. Buffer samples so disk writes never delay first paint.
using Clock=std::chrono::steady_clock;
struct Sample {const char* label;double ms,privateMiB,workingMiB;};
inline constexpr unsigned capacity=24;
inline Sample samples[capacity]{};
inline unsigned count=0;
inline Clock::time_point start;
inline bool active=false;
inline void Mark(const char* label){
    if(!active||count>=capacity)return;
    const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    PROCESS_MEMORY_COUNTERS_EX m{};
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m))return;
    samples[count++]={label,ms,m.PrivateUsage/1048576.,m.WorkingSetSize/1048576.};
}
inline void Begin(bool smoke){
    if(!smoke||!GetEnvironmentVariableW(L"LPDF_STARTUP_TRACE",nullptr,0))return;
    active=true;start=Clock::now();Mark("entry");
}
inline void Save(){
    if(!count)return;
    FILE* out=nullptr;if(fopen_s(&out,"startup.csv","w"))return;
    fprintf(out,"phase,ms,privateMiB,workingMiB\n");
    for(unsigned i=0;i<count;++i){const auto& s=samples[i];fprintf(out,"%s,%.3f,%.2f,%.2f\n",s.label,s.ms,s.privateMiB,s.workingMiB);}
    fclose(out);
}
}
