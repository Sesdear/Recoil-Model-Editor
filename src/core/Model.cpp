#include "core/Model.h"

#include <algorithm>

namespace rme {

namespace {
Piece makeRootPiece() {
    Piece p;
    p.id = kRootPieceId;
    p.name = "root";
    p.parent = kInvalidPiece;
    return p;
}
} // namespace

Model Model::makeDefault(std::string name) {
    Model m;
    m.name = std::move(name);
    m.pieces.push_back(makeRootPiece());
    m.nextPieceId = kRootPieceId + 1;
    m.materials.push_back(Material{});
    m.exportSettings.unitName = m.name;
    return m;
}

Piece* Model::findPiece(PieceId id) {
    for (auto& p : pieces) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

const Piece* Model::findPiece(PieceId id) const {
    for (const auto& p : pieces) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

int Model::indexOfPiece(PieceId id) const {
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (pieces[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

Piece& Model::root() {
    Piece* p = findPiece(kRootPieceId);
    if (!p) {
        pieces.insert(pieces.begin(), makeRootPiece());
        p = &pieces.front();
    }
    return *p;
}

const Piece& Model::root() const {
    for (const auto& p : pieces) {
        if (p.id == kRootPieceId) return p;
    }
    return pieces.front();
}

int Model::findMaterial(const std::string& materialName) const {
    for (size_t i = 0; i < materials.size(); ++i) {
        if (materials[i].name == materialName) return static_cast<int>(i);
    }
    return -1;
}

int Model::ensureMaterial(const std::string& materialName) {
    const int existing = findMaterial(materialName);
    if (existing >= 0) return existing;
    Material m;
    m.name = materialName.empty() ? "default" : materialName;
    materials.push_back(std::move(m));
    return static_cast<int>(materials.size() - 1);
}

} // namespace rme
