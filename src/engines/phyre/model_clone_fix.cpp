// SPDX-License-Identifier: MIT
#include "model_clone_fix.h"

#include "../../core/log.h"
#include "../../core/module_lifetime.h"
#include "../../core/page_patch.h"

namespace atfix {
extern Log log;

namespace {

using GetRoot = void* (*)(void*);
using Clone = void* (*)(void*, void*, void*, int*);
GetRoot getRoot;
Clone cloneRoot;

// The setup immediately before the patched block saves the destination
// database (r13) at cloner+0x38. Keep the game's own status output: the
// builder reads its low byte again during successful-path cleanup.
void* copyModelRoot(void* sourceDatabase, BYTE* model, BYTE* cloner, int* status) {
  void* destination;
  std::memcpy(&destination, cloner + 0x38, sizeof(destination));
  void* source = getRoot(sourceDatabase);
  void* root = nullptr;
  if (source)
    root = cloneRoot(source, destination, cloner, status);
  std::memcpy(model + 0x250, &root, sizeof(root));
  if (!root) {
    if (source)
      log("MODEL_CLONE skipped failed model build status=", *status);
    else
      log("MODEL_CLONE skipped model with no source root");
  }
  return root;
}

constexpr uintptr_t kBuilder = 0xbbce0;
constexpr uintptr_t kGetRoot = 0x52da90;
constexpr uintptr_t kClone = 0x4762a0;
constexpr uintptr_t kCopy = 0xbbda0;
constexpr uintptr_t kCleanup = 0xbc994;
constexpr std::array<BYTE, 16> kBuilderEntry = {
  0x4c, 0x89, 0x44, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
};
constexpr std::array<BYTE, 12> kGetRootEntry = {
  0x48, 0x8b, 0x41, 0x60, 0x48, 0x8b, 0x08, 0x48, 0x85, 0xc9, 0x74, 0x18,
};
constexpr std::array<BYTE, 14> kCloneEntry = {
  0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xec, 0xd0, 0x00, 0x00, 0x00,
};
constexpr std::array<BYTE, 38> kOriginal = {
  0x48, 0x8b, 0xcf, 0xe8, 0xe8, 0x1c, 0x47, 0x00, 0x4c, 0x8d, 0x8d, 0xb0, 0x01,
  0x00, 0x00, 0x4c, 0x8d, 0x45, 0x90, 0x49, 0x8b, 0xd5, 0x48, 0x8b, 0xc8, 0xe8,
  0xe2, 0xa4, 0x3b, 0x00, 0x49, 0x89, 0x84, 0x24, 0x50, 0x02, 0x00, 0x00,
};
constexpr std::array<BYTE, 26> kSetup = {
  0x48, 0x89, 0x7d, 0xc0, 0x4c, 0x89, 0x6d, 0xc8, 0x45, 0x33, 0xf6, 0x4c, 0x89,
  0x75, 0xd0, 0x48, 0x8d, 0x05, 0x34, 0x2e, 0x69, 0x00, 0x48, 0x89, 0x45, 0x90,
};
constexpr std::array<BYTE, 9> kFinalize = {
  0x48, 0x8d, 0x4d, 0x90, 0xe8, 0x31, 0x7e, 0x3b, 0x00,
};
constexpr std::array<BYTE, 24> kCleanupCode = {
  0x48, 0x8d, 0x4d, 0x90, 0xe8, 0xd3, 0x70, 0x3b, 0x00, 0x90, 0x48, 0x85,
  0xff, 0x74, 0x09, 0x48, 0x8b, 0xcf, 0xe8, 0x55, 0x8d, 0x3a, 0x00, 0x90,
};

}  // namespace

void installModelCloneFix(BYTE* base, const Game& game) {
  if (game.atlasVariant != AtlasRorona || game.exeBuild != BuildEnglish)
    return;
  BYTE* site = base + kCopy;
  if (!matches(base + kBuilder, kBuilderEntry) ||
      !matches(base + kGetRoot, kGetRootEntry) ||
      !matches(base + kClone, kCloneEntry) ||
      !matches(site - kSetup.size(), kSetup) || !matches(site, kOriginal) ||
      !matches(site + kOriginal.size(), kFinalize) ||
      !matches(base + kCleanup, kCleanupCode)) {
    log("FIXES model_clone_guard=signature_mismatch");
    return;
  }
  if (!retainModuleForProcessLifetime()) {
    log("FIXES model_clone_guard=module_retention_failed");
    return;
  }
  getRoot = reinterpret_cast<GetRoot>(base + kGetRoot);
  cloneRoot = reinterpret_cast<Clone>(base + kClone);

  // The builder has already reserved Windows x64 call shadow space. Keep the
  // new call inside its original clone-call unwind region and leave rsp alone.
  std::array<BYTE, kOriginal.size()> code = {
    0x48, 0x8b, 0xcf,                       // mov rcx,rdi (source database)
    0x49, 0x8b, 0xd4,                       // mov rdx,r12 (character model)
    0x4c, 0x8d, 0x45, 0x90,                  // lea r8,[rbp-0x70] (cloner)
    0x4c, 0x8d, 0x8d, 0xb0, 0x01, 0x00, 0x00,   // lea r9,[rbp+0x1b0] (status)
    0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0,            // mov rax,copyModelRoot
    0xff, 0xd0,                            // call rax
    0x48, 0x85, 0xc0,                       // test rax,rax
    0x0f, 0x84, 0, 0, 0, 0,                    // jz cleanup
  };
  const uintptr_t callback = reinterpret_cast<uintptr_t>(&copyModelRoot);
  const int32_t jump = static_cast<int32_t>(kCleanup - (kCopy + code.size()));
  std::memcpy(code.data() + 19, &callback, sizeof(callback));
  std::memcpy(code.data() + code.size() - sizeof(jump), &jump, sizeof(jump));
  PagePatchTransaction transaction;
  if (!transaction.replace(site, kOriginal, code)) {
    log("FIXES model_clone_guard=failed stage=",
      pagePatchStageName(transaction.failure().stage),
      " rollback=", pagePatchStageName(transaction.rollbackFailure().stage));
    return;
  }
  transaction.commit();
  log("FIXES model_clone_guard=active");
}

}  // namespace atfix
