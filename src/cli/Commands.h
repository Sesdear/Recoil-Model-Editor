#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace rme::cli {

bool isCommandName(const std::string& name);
void printMainHelp(std::ostream& os);
bool printCommandHelp(const std::string& command, std::ostream& os);
bool printVersion(std::ostream& os);

int runConvert(const std::vector<std::string>& args, size_t start);
int runPackage(const std::vector<std::string>& args, size_t start);
int runInfo(const std::vector<std::string>& args, size_t start);
int runValidate(const std::vector<std::string>& args, size_t start);
int runOptimize(const std::vector<std::string>& args, size_t start);
int runBatch(const std::vector<std::string>& args, size_t start);

} // namespace rme::cli
