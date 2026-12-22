#include <gtest/gtest.h>

#include "TestUtils.h"

#include "formats/s3o/S3OFormat.h"
#include "project/ProjectIO.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <unistd.h>

namespace rme {
namespace {

using namespace rme::test;

std::string cliBinary() {
    const char* env = std::getenv("RME_CLI_BIN");
    if (env != nullptr && env[0] != '\0' && ::access(env, X_OK) == 0) return env;
#ifdef RME_CLI_DEFAULT_PATH
    const std::string fallback = RME_CLI_DEFAULT_PATH;
    if (::access(fallback.c_str(), X_OK) == 0) return fallback;
#endif
    return {};
}

#define REQUIRE_CLI(cli)                                                           \
    std::string cli = cliBinary();                                                 \
    if (cli.empty()) GTEST_SKIP() << "rmodel CLI binary not found (set RME_CLI_BIN)"

ProcessResult runCli(const std::string& cli, const std::vector<std::string>& args,
                     const std::string& cwd = {}) {
    std::vector<std::string> full;
    full.reserve(args.size() + 1);
    full.push_back(cli);
    full.insert(full.end(), args.begin(), args.end());
    return runProcess(full, cwd, {}, 30000);
}

std::string joinResult(const ProcessResult& r) {
    return r.out + "\n--- stderr ---\n" + r.err;
}

void writeTriObj(const std::string& path, float scale = 1.0f) {
    auto f = [](float v) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.9g", v);
        return std::string(buf);
    };
    writeText(path,
              "o tri\n"
              "v " + f(0 * scale) + " 0 0\n"
              "v " + f(1 * scale) + " 0 0\n"
              "v 0 " + f(1 * scale) + " 0\n"
              "vt 0 0\n"
              "vt 1 0\n"
              "vt 0 1\n"
              "vn 0 0 1\n"
              "f 1/1/1 2/2/1 3/3/1\n");
}

std::string writeGridObj(const std::string& path, int nx, int ny) {
    const Mesh grid = makeGridMesh(nx, ny, 1.0f);
    std::string text = "o grid\n";
    for (const Vertex& v : grid.vertices) {
        text += "v " + std::to_string(v.position.x) + " " + std::to_string(v.position.y) + " " +
                std::to_string(v.position.z) + "\n";
    }
    // Faces with shared vertex indices (1-based).
    text += "vt 0 0\nvt 1 0\nvt 0 1\nvn 0 0 1\n";
    for (size_t t = 0; t + 2 < grid.indices.size(); t += 3) {
        text += "f " + std::to_string(grid.indices[t] + 1) + "/1/1 " +
                std::to_string(grid.indices[t + 1] + 1) + "/2/1 " +
                std::to_string(grid.indices[t + 2] + 1) + "/3/1\n";
    }
    writeText(path, text);
    return path;
}

size_t countS3OTriangles(const s3o::S3OPiece& piece) {
    size_t count = piece.indices.size() / 3;
    for (const auto& child : piece.children) count += countS3OTriangles(child);
    return count;
}

bool hasQuotedAssign(const std::string& code, const std::string& key, const std::string& value) {
    size_t pos = 0;
    while ((pos = code.find(key, pos)) != std::string::npos) {
        pos += key.size();
        size_t i = pos;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '=') continue;
        ++i;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '"') continue;
        ++i;
        std::string raw;
        bool escaped = false;
        for (; i < code.size(); ++i) {
            if (escaped) {
                raw.push_back(code[i]);
                escaped = false;
                continue;
            }
            if (code[i] == '\\') {
                escaped = true;
                continue;
            }
            if (code[i] == '"') break;
            raw.push_back(code[i]);
        }
        if (raw == value) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Help, version, usage and exit codes
// ---------------------------------------------------------------------------

TEST(CliTest, HelpVersionAndExitCodes) {
    REQUIRE_CLI(cli);
    TempDir tmp("cli_help_");

    {
        const ProcessResult r = runCli(cli, {"--help"});
        EXPECT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("Usage:"), std::string::npos);
        EXPECT_NE(r.out.find("convert"), std::string::npos);
        EXPECT_NE(r.out.find("Exit codes:"), std::string::npos);
    }
    {
        const ProcessResult r = runCli(cli, {"--version"});
        EXPECT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("rmodel"), std::string::npos);
        EXPECT_FALSE(r.out.empty());
    }
    {
        const ProcessResult r = runCli(cli, {"help", "convert"});
        EXPECT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("convert"), std::string::npos);
        EXPECT_NE(r.out.find("Usage"), std::string::npos);
    }
    {
        const ProcessResult r = runCli(cli, {"convert", "--help"});
        EXPECT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("--scale"), std::string::npos);
    }

    // Usage errors (exit code 2).
    const std::vector<std::vector<std::string>> usageCases = {
        {},
        {"unknown-command"},
        {"convert"},
        {"convert", "a.obj"},
        {"convert", "a.obj", "out.txt"},
        {"convert", "a.obj", "out.lua"},
        {"convert", "a.obj", "out.s3o", "--scale", "not-a-number"},
        {"convert", "a.obj", "out.s3o", "--scale", "0"},
        {"info"},
        {"info", "a.s3o", "b.s3o"},
        {"validate"},
        {"validate", "a.s3o", "b.s3o"},
        {"optimize"},
        {"optimize", "input.obj"},
        {"batch"},
        {"batch", "only-one"},
        {"help", "nosuchcommand"},
    };
    for (const auto& args : usageCases) {
        SCOPED_TRACE(args.empty() ? std::string("(no args)") : [&] {
            std::string s;
            for (const auto& a : args) s += a + " ";
            return s;
        }());
        const ProcessResult r = runCli(cli, args);
        EXPECT_EQ(r.exitCode, 2) << joinResult(r);
        EXPECT_FALSE(r.err.empty());
    }

    // Runtime failures (exit code 1).
    {
        const ProcessResult r = runCli(cli, {"convert", tmp.file("missing.obj"),
                                             tmp.file("out.s3o")});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_FALSE(r.err.empty());
    }
    {
        const ProcessResult r = runCli(cli, {"info", tmp.file("missing.s3o")});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
    }
    {
        const ProcessResult r = runCli(cli, {"validate", tmp.file("missing.rmodel")});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
    }
    {
        const ProcessResult r = runCli(cli, {"info", "--json", tmp.file("missing.s3o")});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_NE(r.out.find("\"ok\": false"), std::string::npos) << joinResult(r);
        EXPECT_NE(r.out.find("\"error\""), std::string::npos) << joinResult(r);
    }
}

// ---------------------------------------------------------------------------
// convert / info / validate
// ---------------------------------------------------------------------------

TEST(CliTest, ConvertObjToS3OAndRModelPlusInfoValidate) {
    REQUIRE_CLI(cli);
    TempDir tmp("cli_convert_");
    const std::string objPath = tmp.file("tri.obj");
    writeTriObj(objPath);

    auto runCliInTmp = [&](const std::vector<std::string>& args) {
        return runCli(cli, args, tmp.str());
    };

    // OBJ -> S3O with explicit name.
    {
        const ProcessResult r =
            runCliInTmp({"convert", "tri.obj", "out/crate.s3o", "--name", "crate"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.err.find("Wrote"), std::string::npos) << joinResult(r);
        ASSERT_TRUE(fileExists(tmp.file("out/crate.s3o")));
        auto parsed = s3o::readFile(tmp.file("out/crate.s3o"));
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->version, 0);
        EXPECT_EQ(countS3OTriangles(parsed->root), 1u);
    }
    // S3O -> rmodel project.
    {
        const ProcessResult r =
            runCliInTmp({"convert", "out/crate.s3o", "out/crate.rmodel"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        ASSERT_TRUE(fileExists(tmp.file("out/crate.rmodel")));
        auto project = project::loadProjectFile(tmp.file("out/crate.rmodel"));
        ASSERT_TRUE(project.ok()) << joinDiagnostics(project.diagnostics);
        EXPECT_EQ(project->name, "crate");
        EXPECT_EQ(computeStats(*project).triangles, 1u);
    }
    // info --json on S3O and human info.
    {
        const ProcessResult r = runCliInTmp({"info", "--json", "out/crate.s3o"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("\"format\": \"s3o\""), std::string::npos) << joinResult(r);
        EXPECT_NE(r.out.find("\"triangles\": 1"), std::string::npos) << joinResult(r);
        EXPECT_NE(r.out.find("\"validation\""), std::string::npos);
    }
    {
        const ProcessResult r = runCliInTmp({"info", "--json", "out/crate.rmodel"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("\"format\": \"rmodel\""), std::string::npos) << joinResult(r);
        EXPECT_NE(r.out.find("\"triangles\": 1"), std::string::npos);
    }
    {
        const ProcessResult r = runCliInTmp({"info", "out/crate.s3o"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("S3O metadata:"), std::string::npos);
        EXPECT_NE(r.out.find("Statistics:"), std::string::npos);
        EXPECT_NE(r.out.find("Piece tree:"), std::string::npos);
        EXPECT_NE(r.out.find("Validation:"), std::string::npos);
    }
    // validate good files.
    for (const char* file : {"out/crate.s3o", "out/crate.rmodel"}) {
        const ProcessResult r = runCliInTmp({"validate", file});
        EXPECT_EQ(r.exitCode, 0) << file << "\n" << joinResult(r);
        const ProcessResult jr = runCliInTmp({"validate", "--json", file});
        EXPECT_EQ(jr.exitCode, 0) << joinResult(jr);
        EXPECT_NE(jr.out.find("\"ok\": true"), std::string::npos) << joinResult(jr);
    }
    // validate corrupt file -> exit 1; --json reports ok=false.
    ASSERT_TRUE(writeText(tmp.file("bad.s3o"), "not an s3o"));
    {
        const ProcessResult r = runCliInTmp({"validate", "bad.s3o"});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_FALSE(r.err.empty());
        const ProcessResult jr = runCliInTmp({"validate", "--json", "bad.s3o"});
        EXPECT_EQ(jr.exitCode, 1) << joinResult(jr);
        EXPECT_NE(jr.out.find("\"ok\": false"), std::string::npos) << joinResult(jr);
    }
    // Existing output requires --overwrite.
    {
        const ProcessResult r = runCliInTmp({"convert", "tri.obj", "out/crate.s3o"});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_NE(r.err.find("already exists"), std::string::npos) << joinResult(r);
        const ProcessResult ok =
            runCliInTmp({"convert", "tri.obj", "out/crate.s3o", "--overwrite"});
        EXPECT_EQ(ok.exitCode, 0) << joinResult(ok);
    }
    // Runtime failure: missing input.
    {
        const ProcessResult r =
            runCliInTmp({"convert", "missing.obj", "out/missing.s3o"});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_FALSE(fileExists(tmp.file("out/missing.s3o")));
    }
}

// ---------------------------------------------------------------------------
// optimize --lod
// ---------------------------------------------------------------------------

TEST(CliTest, OptimizeWithLod) {
    REQUIRE_CLI(cli);
    TempDir tmp("cli_opt_");
    const std::string inputObj = writeGridObj(tmp.file("grid.obj"), 8, 8);
    ASSERT_TRUE(fileExists(inputObj));

    // Convert grid OBJ to S3O as optimization input (128 triangles).
    {
        const ProcessResult r = runCli(cli, {"convert", inputObj, tmp.file("grid.s3o")});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
    }
    auto inputFile = s3o::readFile(tmp.file("grid.s3o"));
    ASSERT_TRUE(inputFile.ok());
    const size_t inputTris = countS3OTriangles(inputFile->root);
    EXPECT_EQ(inputTris, 128u);

    {
        const ProcessResult r = runCli(cli, {"optimize", tmp.file("grid.s3o"),
                                             tmp.file("opt.s3o"), "--lod", "0.5",
                                             tmp.file("lod.s3o")});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("Optimized model saved"), std::string::npos) << joinResult(r);
        ASSERT_TRUE(fileExists(tmp.file("opt.s3o")));
        ASSERT_TRUE(fileExists(tmp.file("lod.s3o")));
        auto opt = s3o::readFile(tmp.file("opt.s3o"));
        auto lod = s3o::readFile(tmp.file("lod.s3o"));
        ASSERT_TRUE(opt.ok()) << joinDiagnostics(opt.diagnostics);
        ASSERT_TRUE(lod.ok()) << joinDiagnostics(lod.diagnostics);
        const size_t optTris = countS3OTriangles(opt->root);
        const size_t lodTris = countS3OTriangles(lod->root);
        EXPECT_GT(optTris, 0u);
        EXPECT_LT(lodTris, optTris) << "LOD should have fewer triangles";
        EXPECT_GT(lodTris, 0u);
    }

    // Usage errors for --lod.
    {
        const ProcessResult r = runCli(cli, {"optimize", tmp.file("grid.s3o"),
                                             tmp.file("opt2.s3o"), "--lod", "1.5",
                                             tmp.file("lod2.s3o")});
        EXPECT_EQ(r.exitCode, 2) << joinResult(r);
        EXPECT_FALSE(fileExists(tmp.file("opt2.s3o")));
        EXPECT_FALSE(fileExists(tmp.file("lod2.s3o")));
    }
    {
        const ProcessResult r = runCli(cli, {"optimize", tmp.file("grid.s3o"),
                                             tmp.file("opt3.s3o"), "--lod", "0.5",
                                             tmp.file("opt3.s3o")});
        EXPECT_EQ(r.exitCode, 2) << joinResult(r);
    }
    // Existing output / LOD paths refused without --overwrite.
    {
        const ProcessResult r = runCli(cli, {"optimize", tmp.file("grid.s3o"),
                                             tmp.file("opt.s3o")});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_NE(r.err.find("already exists"), std::string::npos) << joinResult(r);
        const ProcessResult ok = runCli(cli, {"optimize", tmp.file("grid.s3o"),
                                              tmp.file("opt.s3o"), "--overwrite"});
        EXPECT_EQ(ok.exitCode, 0) << joinResult(ok);
    }
    // Optimize non-S3O input requires explicit output.
    {
        const ProcessResult r = runCli(cli, {"optimize", inputObj});
        EXPECT_EQ(r.exitCode, 2) << joinResult(r);
    }
}

// ---------------------------------------------------------------------------
// batch
// ---------------------------------------------------------------------------

TEST(CliTest, BatchConvertsRecursivelyAndReportsSummary) {
    REQUIRE_CLI(cli);
    TempDir tmp("cli_batch_");
    const std::string inDir = tmp.mkdir("in");
    const std::string outDir = tmp.file("out");
    writeTriObj(inDir + "/a.obj");
    writeTriObj(tmp.mkdir("in/sub") + "/b.obj");
    writeText(inDir + "/note.txt", "not a model");

    {
        const ProcessResult r = runCli(cli, {"batch", inDir, outDir});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("Batch summary: 2 converted, 1 skipped, 0 failed (3 file(s))"),
                  std::string::npos)
            << joinResult(r);
        ASSERT_TRUE(fileExists(outDir + "/a.s3o"));
        ASSERT_TRUE(fileExists(outDir + "/sub/b.s3o"));
        EXPECT_FALSE(fileExists(outDir + "/note.txt"));
        EXPECT_FALSE(fileExists(outDir + "/note.s3o"));
        auto a = s3o::readFile(outDir + "/a.s3o");
        auto b = s3o::readFile(outDir + "/sub/b.s3o");
        ASSERT_TRUE(a.ok());
        ASSERT_TRUE(b.ok());
        EXPECT_EQ(countS3OTriangles(a->root), 1u);
        EXPECT_EQ(countS3OTriangles(b->root), 1u);
    }
    const std::vector<uint8_t> aBytes = readBytes(outDir + "/a.s3o");
    // Re-run without --overwrite: existing outputs are skipped.
    {
        const ProcessResult r = runCli(cli, {"batch", inDir, outDir});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("0 converted"), std::string::npos) << joinResult(r);
        EXPECT_NE(r.out.find("3 skipped, 0 failed"), std::string::npos) << joinResult(r);
        EXPECT_EQ(readBytes(outDir + "/a.s3o"), aBytes);
    }
    // With --overwrite outputs are regenerated.
    {
        const ProcessResult r = runCli(cli, {"batch", inDir, outDir, "--overwrite"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("2 converted, 1 skipped, 0 failed"), std::string::npos)
            << joinResult(r);
    }
    // --format rmodel produces project files.
    {
        const std::string outRmodel = tmp.file("out_rmodel");
        const ProcessResult r =
            runCli(cli, {"batch", inDir, outRmodel, "--format", "rmodel"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        ASSERT_TRUE(fileExists(outRmodel + "/a.rmodel"));
        ASSERT_TRUE(fileExists(outRmodel + "/sub/b.rmodel"));
        auto project = project::loadProjectFile(outRmodel + "/a.rmodel");
        ASSERT_TRUE(project.ok()) << joinDiagnostics(project.diagnostics);
        EXPECT_EQ(computeStats(*project).triangles, 1u);
    }
    // Missing input directory is a runtime failure.
    {
        const ProcessResult r = runCli(cli, {"batch", tmp.file("no_such_dir"),
                                             tmp.file("out_missing")});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
    }
}

// ---------------------------------------------------------------------------
// package script overwrite protection
// ---------------------------------------------------------------------------

TEST(CliTest, PackageProtectsScriptsUnlessForceScripts) {
    REQUIRE_CLI(cli);
    TempDir tmp("cli_package_");
    const std::string objPath = tmp.file("tri.obj");
    writeTriObj(objPath);
    const std::string outDir = tmp.file("pkg");

    // Initial package export.
    {
        const ProcessResult r = runCli(cli, {"package", objPath, outDir, "--name", "myunit"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        EXPECT_NE(r.out.find("Package exported to"), std::string::npos) << joinResult(r);
        for (const char* rel : {"objects3d/myunit.s3o", "units/myunit.lua", "scripts/myunit.lua",
                                "scripts/generated/myunit_collision.lua"}) {
            EXPECT_TRUE(fileExists(outDir + "/" + rel)) << rel;
        }
        auto parsed = s3o::readFile(outDir + "/objects3d/myunit.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(countS3OTriangles(parsed->root), 1u);
        const std::string unitDef = readText(outDir + "/units/myunit.lua");
        expectLuaValid(unitDef);
        EXPECT_TRUE(hasQuotedAssign(unitDef, "objectname", "myunit.s3o")) << unitDef;
        EXPECT_TRUE(hasQuotedAssign(unitDef, "script", "myunit.lua")) << unitDef;
        expectLuaValid(readText(outDir + "/scripts/myunit.lua"));
        expectLuaValid(readText(outDir + "/scripts/generated/myunit_collision.lua"));
    }

    // Pre-existing user script blocks package export without --force-scripts.
    const std::string scriptPath = outDir + "/scripts/myunit.lua";
    const std::string userScript = "-- USER SCRIPT\nreturn nil\n";
    ASSERT_TRUE(writeText(scriptPath, userScript));
    {
        const ProcessResult r = runCli(
            cli, {"package", objPath, outDir, "--name", "myunit", "--overwrite"});
        EXPECT_EQ(r.exitCode, 1) << joinResult(r);
        EXPECT_TRUE(r.err.find("Refusing to overwrite") != std::string::npos ||
                    r.err.find("overwrite") != std::string::npos)
            << joinResult(r);
        EXPECT_TRUE(r.err.find("Lua") != std::string::npos ||
                    r.err.find("myunit.lua") != std::string::npos)
            << joinResult(r);
        EXPECT_EQ(readText(scriptPath), userScript);
    }
    // --force-scripts allows overwriting.
    {
        const ProcessResult r = runCli(
            cli, {"package", objPath, outDir, "--name", "myunit", "--overwrite",
                  "--force-scripts"});
        ASSERT_EQ(r.exitCode, 0) << joinResult(r);
        const std::string generated = readText(scriptPath);
        EXPECT_NE(generated, userScript);
        expectLuaValid(generated);
        EXPECT_TRUE(fileExists(outDir + "/objects3d/myunit.s3o"));
    }

    // Without --overwrite, existing model/scripts also block the export.
    {
        const std::string outDir2 = tmp.file("pkg2");
        const ProcessResult first =
            runCli(cli, {"package", objPath, outDir2, "--name", "myunit"});
        ASSERT_EQ(first.exitCode, 0) << joinResult(first);
        const ProcessResult second =
            runCli(cli, {"package", objPath, outDir2, "--name", "myunit"});
        EXPECT_EQ(second.exitCode, 1) << joinResult(second);
    }
}

} // namespace
} // namespace rme
