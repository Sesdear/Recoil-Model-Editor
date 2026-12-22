#pragma once

#include <gtest/gtest.h>

#include "core/Geometry.h"
#include "core/Mesh.h"
#include "core/Model.h"
#include "core/Result.h"
#include "core/Validation.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace rme::test {

// ---------------------------------------------------------------------------
// Temporary directories and files
// ---------------------------------------------------------------------------

class TempDir {
public:
    explicit TempDir(const std::string& prefix = "rme_test_") {
        static std::atomic<uint64_t> counter{0};
        const auto base = std::filesystem::temp_directory_path();
        const auto stamp = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        for (int attempt = 0; attempt < 100; ++attempt) {
            const uint64_t n = counter.fetch_add(1);
            const auto candidate =
                base / (prefix + std::to_string(static_cast<long long>(::getpid())) + "_" +
                        std::to_string(stamp) + "_" + std::to_string(n) + "_" +
                        std::to_string(attempt));
            std::error_code ec;
            if (std::filesystem::create_directories(candidate, ec) && !ec) {
                path_ = candidate;
                return;
            }
        }
        path_ = base / (prefix + "fallback_" + std::to_string(counter.fetch_add(1)));
        std::filesystem::create_directories(path_);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const noexcept { return path_; }
    std::string str() const { return path_.string(); }
    std::string file(const std::string& relative) const {
        return (path_ / relative).string();
    }
    std::string mkdir(const std::string& relative) const {
        const auto p = path_ / relative;
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p.string();
    }

private:
    std::filesystem::path path_;
};

inline bool writeBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    out.flush();
    return static_cast<bool>(out);
}

inline bool writeText(const std::string& path, const std::string& text) {
    return writeBytes(path, std::vector<uint8_t>(text.begin(), text.end()));
}

inline std::vector<uint8_t> readBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    in.seekg(0, std::ios::beg);
    if (size > 0) {
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    }
    if (!in) return {};
    return bytes;
}

inline std::string readText(const std::string& path) {
    const auto bytes = readBytes(path);
    return std::string(bytes.begin(), bytes.end());
}

inline bool fileExists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

inline uintmax_t fileSize(const std::string& path) {
    std::error_code ec;
    return std::filesystem::file_size(path, ec);
}

inline std::string testDataPath(const std::string& relative) {
#ifdef RME_TEST_DATA_DIR
    return (std::filesystem::path(RME_TEST_DATA_DIR) / relative).string();
#else
    return (std::filesystem::path("tests/data") / relative).string();
#endif
}

// ---------------------------------------------------------------------------
// Little-endian byte helpers (for S3O / binary fixture mutation)
// ---------------------------------------------------------------------------

inline uint32_t readU32LE(const std::vector<uint8_t>& b, size_t off) {
    return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
           (static_cast<uint32_t>(b[off + 2]) << 16) |
           (static_cast<uint32_t>(b[off + 3]) << 24);
}

inline int32_t readI32LE(const std::vector<uint8_t>& b, size_t off) {
    return static_cast<int32_t>(readU32LE(b, off));
}

inline float readF32LE(const std::vector<uint8_t>& b, size_t off) {
    const uint32_t bits = readU32LE(b, off);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline void writeU32LE(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    b[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    b[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void writeI32LE(std::vector<uint8_t>& b, size_t off, int32_t v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    writeU32LE(b, off, bits);
}

inline void writeF32LE(std::vector<uint8_t>& b, size_t off, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    writeU32LE(b, off, bits);
}

// ---------------------------------------------------------------------------
// Numeric comparison helpers
// ---------------------------------------------------------------------------

inline bool near(float a, float b, float eps = 1e-4f) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

inline bool nearVec3(const Vec3& a, const Vec3& b, float eps = 1e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

inline bool nearVec2(const Vec2& a, const Vec2& b, float eps = 1e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps);
}

inline bool nearMat4(const Mat4& a, const Mat4& b, float eps = 1e-4f) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!near(a[c][r], b[c][r], eps)) return false;
        }
    }
    return true;
}

inline bool nearQuat(const Quat& a, const Quat& b, float eps = 1e-4f) {
    const float dot = std::fabs(glm::dot(glm::normalize(a), glm::normalize(b)));
    return std::fabs(dot - 1.0f) <= eps;
}

inline ::testing::AssertionResult vec3NearResult(const char* ea, const char* eb, const char* ee,
                                                 const Vec3& a, const Vec3& b, float eps) {
    if (nearVec3(a, b, eps)) return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure()
           << ea << " = (" << a.x << ", " << a.y << ", " << a.z << ") is not near " << eb << " = ("
           << b.x << ", " << b.y << ", " << b.z << ") within " << ee << " (" << eps << ")";
}

#define EXPECT_VEC3_NEAR(a, b, eps) EXPECT_PRED_FORMAT3(vec3NearResult, a, b, eps)
#define ASSERT_VEC3_NEAR(a, b, eps) ASSERT_PRED_FORMAT3(vec3NearResult, a, b, eps)

// ---------------------------------------------------------------------------
// Diagnostics helpers
// ---------------------------------------------------------------------------

inline bool hasSeverity(const std::vector<Diagnostic>& diags, Severity severity) {
    for (const auto& d : diags) {
        if (d.severity == severity) return true;
    }
    return false;
}

inline bool hasError(const std::vector<Diagnostic>& diags) {
    return hasSeverity(diags, Severity::Error);
}

inline bool hasWarning(const std::vector<Diagnostic>& diags) {
    return hasSeverity(diags, Severity::Warning);
}

inline bool hasDiagContaining(const std::vector<Diagnostic>& diags, Severity severity,
                              const std::string& needle) {
    for (const auto& d : diags) {
        if (d.severity == severity && d.message.find(needle) != std::string::npos) return true;
    }
    return false;
}

inline bool hasDiagContainingAny(const std::vector<Diagnostic>& diags, Severity severity,
                                 std::initializer_list<const char*> needles) {
    for (const auto& d : diags) {
        if (d.severity != severity) continue;
        for (const char* needle : needles) {
            if (d.message.find(needle) != std::string::npos) return true;
        }
    }
    return false;
}

inline std::string joinDiagnostics(const std::vector<Diagnostic>& diags) {
    std::string out;
    for (const auto& d : diags) {
        out += (d.severity == Severity::Error ? "[ERROR] " : d.severity == Severity::Warning
                                                                       ? "[WARN] "
                                                                       : "[INFO] ");
        out += d.message;
        out += '\n';
    }
    return out;
}

inline bool hasIssueContaining(const std::vector<ValidationIssue>& issues, Severity severity,
                               const std::string& needle) {
    for (const auto& issue : issues) {
        if (issue.severity != severity) continue;
        if (issue.code.find(needle) != std::string::npos ||
            issue.message.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Mesh and model builders
// ---------------------------------------------------------------------------

inline Vertex makeVertex(const Vec3& position, const Vec3& normal = Vec3(0.0f, 0.0f, 1.0f),
                         const Vec2& uv = Vec2(0.0f, 0.0f)) {
    Vertex v;
    v.position = position;
    v.normal = normal;
    v.uv = uv;
    return v;
}

/// Single triangle in the XY plane, CCW when viewed from +Z.
inline Mesh makeTriangleMesh() {
    Mesh m;
    m.vertices = {
        makeVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        makeVertex({1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        makeVertex({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    m.indices = {0, 1, 2};
    return m;
}

/// Axis-aligned quad (2 triangles) spanning [0,w] x [0,h] in the XY plane.
inline Mesh makeQuadMesh(float w = 1.0f, float h = 1.0f) {
    Mesh m;
    m.vertices = {
        makeVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        makeVertex({w, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        makeVertex({w, h, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}),
        makeVertex({0.0f, h, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    m.indices = {0, 1, 2, 0, 2, 3};
    return m;
}

/// Cube centered at origin with size edge length; 24 vertices, 12 triangles,
/// outward CCW winding and per-face normals.
inline Mesh makeCubeMesh(float size = 1.0f, const Vec3& center = Vec3(0.0f)) {
    const float h = size * 0.5f;
    const Vec3 c = center;
    Mesh m;
    auto addFace = [&](const Vec3& n, const Vec3& u, const Vec3& v) {
        const uint32_t base = static_cast<uint32_t>(m.vertices.size());
        const Vec3 origin = c + n * h;
        m.vertices.push_back(makeVertex(origin - u * h - v * h, n, {0.0f, 0.0f}));
        m.vertices.push_back(makeVertex(origin + u * h - v * h, n, {1.0f, 0.0f}));
        m.vertices.push_back(makeVertex(origin + u * h + v * h, n, {1.0f, 1.0f}));
        m.vertices.push_back(makeVertex(origin - u * h + v * h, n, {0.0f, 1.0f}));
        m.indices.push_back(base + 0);
        m.indices.push_back(base + 1);
        m.indices.push_back(base + 2);
        m.indices.push_back(base + 0);
        m.indices.push_back(base + 2);
        m.indices.push_back(base + 3);
    };
    addFace({0, 0, 1}, {1, 0, 0}, {0, 1, 0});   // +Z
    addFace({0, 0, -1}, {-1, 0, 0}, {0, 1, 0}); // -Z
    addFace({1, 0, 0}, {0, -1, 0}, {0, 0, 1});  // +X
    addFace({-1, 0, 0}, {0, 1, 0}, {0, 0, 1});  // -X
    addFace({0, 1, 0}, {1, 0, 0}, {0, 0, -1});  // +Y
    addFace({0, -1, 0}, {1, 0, 0}, {0, 0, 1});  // -Y
    return m;
}

/// Flat grid in the XY plane with (nx+1)*(ny+1) vertices and 2*nx*ny triangles.
inline Mesh makeGridMesh(int nx, int ny, float step = 1.0f) {
    Mesh m;
    m.vertices.reserve(static_cast<size_t>(nx + 1) * static_cast<size_t>(ny + 1));
    for (int y = 0; y <= ny; ++y) {
        for (int x = 0; x <= nx; ++x) {
            const float px = static_cast<float>(x) * step;
            const float py = static_cast<float>(y) * step;
            m.vertices.push_back(makeVertex({px, py, 0.0f}, {0.0f, 0.0f, 1.0f},
                                            {static_cast<float>(x) / static_cast<float>(nx),
                                             static_cast<float>(y) / static_cast<float>(ny)}));
        }
    }
    const int stride = nx + 1;
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            const uint32_t a = static_cast<uint32_t>(y * stride + x);
            const uint32_t b = a + 1;
            const uint32_t c = a + static_cast<uint32_t>(stride);
            const uint32_t d = c + 1;
            m.indices.push_back(a);
            m.indices.push_back(b);
            m.indices.push_back(d);
            m.indices.push_back(a);
            m.indices.push_back(d);
            m.indices.push_back(c);
        }
    }
    return m;
}

/// UV sphere mesh (outward winding, smooth normals = position normalized).
inline Mesh makeSphereMesh(int rings = 16, int segments = 24, float radius = 1.0f) {
    Mesh m;
    const int stride = segments + 1;
    for (int r = 0; r <= rings; ++r) {
        const float theta = kPi * static_cast<float>(r) / static_cast<float>(rings);
        const float y = std::cos(theta);
        const float sr = std::sin(theta);
        for (int s = 0; s <= segments; ++s) {
            const float phi = 2.0f * kPi * static_cast<float>(s) / static_cast<float>(segments);
            const float x = sr * std::cos(phi);
            const float z = sr * std::sin(phi);
            const Vec3 n(x, y, z);
            m.vertices.push_back(makeVertex(n * radius, n,
                                            {static_cast<float>(s) / static_cast<float>(segments),
                                             static_cast<float>(r) / static_cast<float>(rings)}));
        }
    }
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const uint32_t a = static_cast<uint32_t>(r * stride + s);
            const uint32_t b = a + 1;
            const uint32_t c = a + static_cast<uint32_t>(stride);
            const uint32_t d = c + 1;
            if (r != 0) {
                m.indices.push_back(a);
                m.indices.push_back(c);
                m.indices.push_back(b);
            }
            if (r != rings - 1) {
                m.indices.push_back(b);
                m.indices.push_back(c);
                m.indices.push_back(d);
            }
        }
    }
    return m;
}

/// Adds a piece directly to the model (independent of SceneOps) and updates
/// parent child list and nextPieceId. Does not sanitize the name.
inline PieceId addTestPiece(Model& model, PieceId parent, const std::string& name, const Mesh& mesh,
                            const Transform& transform = {}, int material = 0,
                            bool marker = false) {
    Piece piece;
    piece.id = model.allocatePieceId();
    if (piece.id < kRootPieceId + 1) piece.id = model.nextPieceId++;
    piece.name = name;
    piece.parent = parent;
    piece.transform = transform;
    piece.mesh = mesh;
    piece.material = material;
    piece.marker = marker;
    piece.collision.type = CollisionType::Disabled;
    piece.collision.scales = Vec3(1.0f);
    piece.collision.offsets = Vec3(0.0f);
    const PieceId id = piece.id;
    if (Piece* p = model.findPiece(parent)) p->children.push_back(id);
    model.pieces.push_back(std::move(piece));
    return id;
}

inline Model makeDefaultModelWithCube(const std::string& name = "unit") {
    Model model = Model::makeDefault(name);
    model.root().mesh = makeCubeMesh();
    model.root().material = 0;
    return model;
}

// ---------------------------------------------------------------------------
// Process execution (CLI and Lua syntax checks)
// ---------------------------------------------------------------------------

struct ProcessResult {
    bool started = false;
    bool exited = false;
    int exitCode = -1;
    int signalNumber = 0;
    bool timedOut = false;
    std::string out;
    std::string err;
};

inline bool findExecutableOnPath(const std::string& name, std::string& resolved) {
    if (name.find('/') != std::string::npos) {
        if (::access(name.c_str(), X_OK) == 0) {
            resolved = name;
            return true;
        }
        return false;
    }
    const char* pathEnv = std::getenv("PATH");
    const std::string path = pathEnv != nullptr ? pathEnv : "/usr/bin:/bin:/usr/local/bin";
    size_t start = 0;
    while (start <= path.size()) {
        const size_t colon = path.find(':', start);
        const std::string dir = colon == std::string::npos ? path.substr(start)
                                                           : path.substr(start, colon - start);
        const std::string candidate = (dir.empty() ? std::string(".") : dir) + "/" + name;
        if (::access(candidate.c_str(), X_OK) == 0) {
            resolved = candidate;
            return true;
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return false;
}

inline ProcessResult runProcess(const std::vector<std::string>& args,
                                const std::string& cwd = std::string(),
                                const std::vector<std::pair<std::string, std::string>>& env = {},
                                int timeoutMs = 30000) {
    ProcessResult result;
    if (args.empty()) return result;

    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe(outPipe) != 0) return result;
    if (::pipe(errPipe) != 0) {
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        return result;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        return result;
    }
    if (pid == 0) {
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        if (!cwd.empty()) {
            if (::chdir(cwd.c_str()) != 0) ::_exit(126);
        }
        for (const auto& [key, value] : env) ::setenv(key.c_str(), value.c_str(), 1);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const std::string& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }

    result.started = true;
    ::close(outPipe[1]);
    ::close(errPipe[1]);
    ::fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
    ::fcntl(errPipe[0], F_SETFL, O_NONBLOCK);

    auto drainNonBlocking = [](int fd, std::string& target, bool& open) {
        char buffer[4096];
        for (;;) {
            const ssize_t n = ::read(fd, buffer, sizeof(buffer));
            if (n > 0) {
                target.append(buffer, static_cast<size_t>(n));
            } else if (n == 0) {
                open = false;
                break;
            } else if (errno == EINTR) {
                continue;
            } else {
                break; // EAGAIN / EWOULDBLOCK
            }
        }
    };

    bool outOpen = true;
    bool errOpen = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    int status = 0;
    bool reaped = false;
    for (;;) {
        struct pollfd fds[2];
        int count = 0;
        if (outOpen) fds[count++] = {outPipe[0], POLLIN, 0};
        if (errOpen) fds[count++] = {errPipe[0], POLLIN, 0};
        if (count > 0) ::poll(fds, static_cast<nfds_t>(count), 20);

        if (outOpen) drainNonBlocking(outPipe[0], result.out, outOpen);
        if (errOpen) drainNonBlocking(errPipe[0], result.err, errOpen);

        if (!reaped) {
            const pid_t w = ::waitpid(pid, &status, WNOHANG);
            if (w == pid) reaped = true;
        }
        if (reaped && !outOpen && !errOpen) break;
        if (std::chrono::steady_clock::now() > deadline) {
            result.timedOut = true;
            ::kill(pid, SIGKILL);
            if (!reaped) ::waitpid(pid, &status, 0);
            reaped = true;
            drainNonBlocking(outPipe[0], result.out, outOpen);
            drainNonBlocking(errPipe[0], result.err, errOpen);
            break;
        }
        // Once the process is reaped, stdout/stderr write ends are closed; do a
        // final non-blocking drain and stop (avoid hanging on inherited fds).
        if (reaped) {
            drainNonBlocking(outPipe[0], result.out, outOpen);
            drainNonBlocking(errPipe[0], result.err, errOpen);
            break;
        }
    }
    ::close(outPipe[0]);
    ::close(errPipe[0]);

    if (!reaped) {
        ::waitpid(pid, &status, 0);
    }
    result.exited = true;
    if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128 + WTERMSIG(status);
        result.signalNumber = WTERMSIG(status);
    }
    return result;
}

struct LuaCheckResult {
    bool available = false;
    bool ok = false;
    std::string output;
};

inline LuaCheckResult checkLuaSyntax(const std::string& code) {
    LuaCheckResult result;
    std::string luac;
    if (!findExecutableOnPath("luac", luac) && !findExecutableOnPath("/usr/bin/luac", luac)) {
        return result;
    }
    result.available = true;
    TempDir dir("rme_luac_");
    const std::string file = dir.file("check.lua");
    if (!writeText(file, code)) return result;
    const ProcessResult proc = runProcess({luac, "-p", file}, std::string(), {}, 10000);
    result.ok = proc.started && proc.exited && proc.exitCode == 0;
    result.output = proc.out + proc.err;
    return result;
}

inline void expectLuaValid(const std::string& code) {
    const LuaCheckResult check = checkLuaSyntax(code);
    if (!check.available) {
        GTEST_SKIP() << "luac not available; skipping Lua syntax verification";
    }
    EXPECT_TRUE(check.ok) << "luac -p failed: " << check.output << "\n--- code ---\n" << code;
}

} // namespace rme::test
