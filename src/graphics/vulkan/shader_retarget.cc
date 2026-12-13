// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "graphics/vulkan/shader_retarget.h"

#include <unordered_map>

#include "graphics/vulkan/spirv_edit.h"

namespace elixir::vulkan {

namespace {

using namespace spirv;

constexpr std::uint32_t kModelVertex = 0;
constexpr std::uint32_t kModelFragment = 4;
constexpr std::uint32_t kDecorationBlock = 2;
constexpr std::uint32_t kDecorationBufferBlock = 3;
constexpr std::uint32_t kDecorationNonWritable = 24;
constexpr std::uint32_t kSampledImage = 86;
constexpr std::uint32_t kFirstVersionWithoutBufferBlocks = 0x00010400u;

bool Fail(std::string* why, const char* reason) {
  if (why != nullptr) *why = reason;
  return false;
}

struct Pointer {
  std::uint32_t storage = 0;
  std::uint32_t pointee = 0;
};

struct Variable {
  std::uint32_t pointer = 0;
  std::uint32_t storage = 0;
};

struct Split {
  std::uint32_t joined_type = 0;
  std::uint32_t image_type = 0;
  std::uint32_t image_pointer = 0;
  std::uint32_t sampler = 0;
};

void Put(std::vector<std::uint32_t>* out, std::uint32_t op, std::initializer_list<std::uint32_t> operands) {
  out->push_back((static_cast<std::uint32_t>(operands.size() + 1) << 16) | op);
  out->insert(out->end(), operands.begin(), operands.end());
}

}

bool RetargetOwnShader(const std::uint32_t* words, std::size_t count, std::vector<std::uint32_t>* out,
                       std::string* why) {
  if (out == nullptr) return Fail(why, "there is nowhere to put the result");
  if (words == nullptr || count < 6 || words[0] != kMagic) return Fail(why, "it is not SPIR-V");
  if (words[1] >= kFirstVersionWithoutBufferBlocks) return Fail(why, "it is written in a newer form than Elixir's own");
  const std::uint32_t bound = words[3];
  if (bound == 0 || bound > kLargestBound) return Fail(why, "its id bound is out of range");

  std::uint32_t model = ~0u;
  std::unordered_map<std::uint32_t, Pointer> pointers;
  std::unordered_map<std::uint32_t, Variable> variables;
  std::unordered_map<std::uint32_t, std::uint32_t> joined;
  std::unordered_map<std::uint32_t, bool> images;
  std::unordered_map<std::uint32_t, std::uint32_t> members;
  std::unordered_map<std::uint32_t, std::uint32_t> sets;
  std::uint32_t sampler_type = 0;
  for (std::size_t at = 5; at < count;) {
    const std::uint32_t length = words[at] >> 16;
    const std::uint32_t op = words[at] & 0xFFFFu;
    if (length == 0 || length > count - at) return Fail(why, "an instruction runs past its end");
    const std::uint32_t* a = words + at + 1;
    const std::uint32_t n = length - 1;
    if (op == kEntryPoint && n >= 2) {
      if (model != ~0u) return Fail(why, "it has more than one entry");
      model = a[0];
    } else if (op == kTypePointer && n >= 3) {
      pointers[a[0]] = Pointer{a[1], a[2]};
    } else if (op == kTypeSampledImage && n >= 2) {
      joined[a[0]] = a[1];
    } else if (op == kTypeImage && n >= 1) {
      images[a[0]] = true;
    } else if (op == kTypeSampler && n >= 1) {
      sampler_type = a[0];
    } else if (op == kTypeStruct && n >= 1) {
      members[a[0]] = n - 1;
    } else if (op == kVariable && n >= 3) {
      variables[a[1]] = Variable{a[0], a[2]};
    } else if (op == kDecorate && n >= 3 && a[1] == kDecorationSet) {
      sets[a[0]] = a[2];
    }
    at += length;
  }
  if (model != kModelVertex && model != kModelFragment) return Fail(why, "it is neither a vertex nor a pixel shader");
  const std::uint32_t base = model == kModelVertex ? kTranslatedVertexBindings : kTranslatedFragmentBindings;

  std::uint32_t next = bound;
  std::unordered_map<std::uint32_t, bool> blocks;
  std::unordered_map<std::uint32_t, bool> block_variables;
  std::unordered_map<std::uint32_t, Split> splits;
  std::unordered_map<std::uint32_t, bool> pictures;
  std::unordered_map<std::uint32_t, bool> samplers;
  for (const auto& variable : variables) {
    const auto pointer = pointers.find(variable.second.pointer);
    if (pointer == pointers.end()) continue;
    const auto set = sets.find(variable.first);
    if (variable.second.storage == kStorageUniform) {
      if (set == sets.end() || set->second != kTranslatedBufferSet || members.count(pointer->second.pointee) == 0) {
        return Fail(why, "it reads values from a place the target shader layout does not have");
      }
      blocks[pointer->second.pointee] = true;
      block_variables[variable.first] = true;
    } else if (variable.second.storage == kStoragePictures) {
      if (set == sets.end() || set->second != kTranslatedPictureSet) {
        return Fail(why, "it reads a picture from a place the target shader layout does not have");
      }
      if (model != kModelFragment) return Fail(why, "only a pixel shader's pictures can be carried over");
      if (sampler_type != 0 && pointer->second.pointee == sampler_type) {
        samplers[variable.first] = true;
        continue;
      }
      if (images.count(pointer->second.pointee) != 0) {
        pictures[variable.first] = true;
        continue;
      }
      const auto image = joined.find(pointer->second.pointee);
      if (image == joined.end()) return Fail(why, "it reads a picture in a way the target shader layout does not have");
      Split split;
      split.joined_type = pointer->second.pointee;
      split.image_type = image->second;
      split.image_pointer = next++;
      split.sampler = next++;
      splits[variable.first] = split;
    }
  }
  const bool needs_sampler = !splits.empty();
  const std::uint32_t own_sampler_type = needs_sampler && sampler_type == 0 ? next++ : sampler_type;
  const std::uint32_t sampler_pointer = needs_sampler ? next++ : 0;

  std::vector<std::uint32_t> made(words, words + 5);
  made.reserve(count + 64);
  bool types_placed = false;
  for (std::size_t at = 5; at < count;) {
    const std::uint32_t length = words[at] >> 16;
    const std::uint32_t op = words[at] & 0xFFFFu;
    const std::uint32_t* a = words + at + 1;
    const std::uint32_t n = length - 1;
    if (op == kDecorate && n >= 2 && a[1] == kDecorationBlock && blocks.count(a[0]) != 0) {
      Put(&made, kDecorate, {a[0], kDecorationBufferBlock});
      for (std::uint32_t member = 0; member < members[a[0]]; ++member) {
        Put(&made, kMemberDecorate, {a[0], member, kDecorationNonWritable});
      }
    } else if (op == kDecorate && n >= 3 && a[1] == kDecorationBinding && block_variables.count(a[0]) != 0) {
      Put(&made, kDecorate, {a[0], kDecorationBinding, base + a[2]});
    } else if (op == kDecorate && n >= 3 && a[1] == kDecorationBinding &&
               (pictures.count(a[0]) != 0 || samplers.count(a[0]) != 0)) {
      Put(&made, kDecorate, {a[0], kDecorationBinding, base + a[2]});
    } else if (op == kDecorate && n >= 3 && a[1] == kDecorationSet && samplers.count(a[0]) != 0) {
      Put(&made, kDecorate, {a[0], kDecorationSet, kTranslatedSamplerSet});
    } else if (op == kDecorate && n >= 3 && a[1] == kDecorationBinding && splits.count(a[0]) != 0) {
      const Split& split = splits[a[0]];
      Put(&made, kDecorate, {a[0], kDecorationBinding, base + a[2]});
      Put(&made, kDecorate, {split.sampler, kDecorationSet, kTranslatedSamplerSet});
      Put(&made, kDecorate, {split.sampler, kDecorationBinding, base + a[2]});
    } else if (op == kVariable && n >= 3 && splits.count(a[1]) != 0) {
      const Split& split = splits[a[1]];
      if (!types_placed) {
        types_placed = true;
        if (sampler_type == 0) Put(&made, kTypeSampler, {own_sampler_type});
        Put(&made, kTypePointer, {sampler_pointer, kStoragePictures, own_sampler_type});
      }
      Put(&made, kTypePointer, {split.image_pointer, kStoragePictures, split.image_type});
      Put(&made, kVariable, {split.image_pointer, a[1], kStoragePictures});
      Put(&made, kVariable, {sampler_pointer, split.sampler, kStoragePictures});
    } else if (op == kLoad && n >= 3 && splits.count(a[2]) != 0) {
      const Split& split = splits[a[2]];
      const std::uint32_t image = next++;
      const std::uint32_t sampler = next++;
      Put(&made, kLoad, {split.image_type, image, a[2]});
      Put(&made, kLoad, {own_sampler_type, sampler, split.sampler});
      Put(&made, kSampledImage, {split.joined_type, a[1], image, sampler});
    } else {
      bool names_split = false;
      if (op != kDecorate && op != kName && op != kEntryPoint && op != kMemberDecorate) {
        const std::uint32_t first = op == kStore || op == kFunctionCall ? 0u : 2u;
        for (std::uint32_t i = first; i < n && !names_split; ++i) names_split = splits.count(a[i]) != 0 && op != kLoad;
        if (op == kAccessChain || op == kInBoundsAccessChain || op == kFunctionCall || op == kStore ||
            op == kCopyObject) {
          if (names_split) return Fail(why, "it hands a picture on in a way that cannot be carried over");
        }
      }
      made.insert(made.end(), words + at, words + at + length);
    }
    at += length;
  }
  if (next > kLargestBound) return Fail(why, "its id bound is out of range");
  made[3] = next;
  *out = std::move(made);
  return true;
}

}
