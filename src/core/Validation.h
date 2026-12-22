#pragma once

#include "core/Model.h"

#include <string>
#include <vector>

namespace rme {

struct ValidationIssue {
    Severity severity = Severity::Error;
    std::string code;
    std::string message;
    PieceId piece = kInvalidPiece;
};

/// Structural and mathematical validation of the in-memory model. It does not
/// require external files (texture presence is validated by exporters).
std::vector<ValidationIssue> validateModel(const Model& model);
bool hasValidationErrors(const std::vector<ValidationIssue>& issues);
std::string formatValidationIssues(const std::vector<ValidationIssue>& issues);

} // namespace rme
