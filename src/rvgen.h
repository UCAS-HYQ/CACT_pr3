#pragma once
#include <string>

std::string optimizeIR(const std::string& ir, int optLevel);
std::string generateRV64(const std::string& ir);
