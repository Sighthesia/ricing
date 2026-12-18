#pragma once
#include <nlohmann/json.hpp>
#include <string_view>

namespace lazer {
// True when the on-disk layout is a v1 widgets model and the requested move
// targets a visible widget and would change its position. Reads layout.json
// read-only; never writes.
bool layoutActionPossible(int section, int index, std::string_view action);

// Applies a move-left / move-right / move-section to a layoutModel.widgets
// document, matching Quick's visible ordering (order, instanceKey). Only the
// order/section fields of visible entries in the affected sections change;
// unknown fields, disabled entries, array order and duplicate entries stay.
// Throws ConfigStore::MutationRejected when the target is gone or unsupported.
void applyLayoutAction(nlohmann::ordered_json &document, int section, int index, std::string_view action);
} // namespace lazer
