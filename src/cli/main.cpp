#include "cli/Commands.h"
#include "cli/CliSupport.h"

#include <exception>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    try {
        std::vector<std::string> args;
        args.reserve(static_cast<size_t>(argc > 0 ? argc : 0));
        for (int i = 0; i < argc; ++i) args.emplace_back(argv[i] != nullptr ? argv[i] : "");

        if (args.size() < 2) {
            std::cerr << "[ERROR] No command specified.\nRun 'rmodel --help' for usage.\n";
            return rme::cli::kExitUsage;
        }

        const std::string command = args[1];
        if (command == "-h" || command == "--help") {
            if (args.size() >= 3 && rme::cli::isCommandName(args[2])) {
                rme::cli::printCommandHelp(args[2], std::cout);
            } else {
                rme::cli::printMainHelp(std::cout);
            }
            return rme::cli::kExitOk;
        }
        if (command == "help") {
            if (args.size() >= 3) {
                if (!rme::cli::isCommandName(args[2])) {
                    std::cerr << "[ERROR] Unknown command '" << args[2] << "'.\nRun 'rmodel --help' for usage.\n";
                    return rme::cli::kExitUsage;
                }
                rme::cli::printCommandHelp(args[2], std::cout);
            } else {
                rme::cli::printMainHelp(std::cout);
            }
            return rme::cli::kExitOk;
        }
        if (command == "-V" || command == "--version" || command == "version") {
            rme::cli::printVersion(std::cout);
            return rme::cli::kExitOk;
        }
        if (command == "convert") return rme::cli::runConvert(args, 2);
        if (command == "package") return rme::cli::runPackage(args, 2);
        if (command == "info") return rme::cli::runInfo(args, 2);
        if (command == "validate") return rme::cli::runValidate(args, 2);
        if (command == "optimize") return rme::cli::runOptimize(args, 2);
        if (command == "batch") return rme::cli::runBatch(args, 2);

        std::cerr << "[ERROR] Unknown command '" << command << "'.\nRun 'rmodel --help' for usage.\n";
        return rme::cli::kExitUsage;
    } catch (const std::exception& exception) {
        std::cerr << "[ERROR] " << exception.what() << "\n";
        return rme::cli::kExitFailure;
    } catch (...) {
        std::cerr << "[ERROR] Unknown fatal error.\n";
        return rme::cli::kExitFailure;
    }
}
