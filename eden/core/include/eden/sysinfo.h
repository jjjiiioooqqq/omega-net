// Process and machine facts for reports (verifier, viewer traces): memory, CPU, OS.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace eden {

size_t processRssBytes();
size_t processPeakRssBytes();
std::string cpuModelName();
uint64_t totalPhysicalMemoryBytes();
std::string osDescription();
unsigned hardwareThreadCount();
std::string isoTimeNow();  // local time, ISO-8601 with offset
std::string executableDir();

}  // namespace eden
