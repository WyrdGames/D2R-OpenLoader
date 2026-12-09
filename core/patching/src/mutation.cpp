#include "hook_engine.h"
#include "internal.h"
#include "memory.h"

#include <algorithm>
#include <cstring>
#include <memory>

// Mutation service (ID 19, version 1): staged byte, rel32 and inline-hook
// operations that are validated together and committed all or nothing.

namespace openloader::patching {
namespace detail {
namespace {

using namespace D2RL::Mutations;

enum class TxState : uint32_t {
	Open           = 0,
	Committing     = 1,
	Committed      = 2,
	FailedRestored = 3,
	RollbackFailed = 4,
	Closed         = 5,
};

enum class OpKind : uint32_t { Bytes, Rel32, Hook };

struct Operation {
	OperationHandle      handle = InvalidOperationHandle;
	OpKind               kind   = OpKind::Bytes;
	uint64_t             rva    = 0;
	std::vector<uint8_t> expected;
	std::vector<uint8_t> replacement;  // bytes; rel32 fills it at commit
	uint64_t             targetRva = 0;
	D2RL::Rel32PatchKind relKind   = D2RL::Rel32PatchKind::Jump;
	void*                detour    = nullptr;
	uint8_t*             address   = nullptr;
	bool                 prepared  = false;
	void*                trampoline = nullptr;
	hooks::LinkId        link      = 0;
	uint64_t             token     = 0;
};

struct Transaction {
	TransactionHandle      handle = InvalidTransactionHandle;
	OwnerId                owner  = NoOwner;
	std::string            pluginId;
	TxState                state  = TxState::Open;
	std::vector<Operation> ops;
};

std::mutex                                g_mutationMutex;
std::vector<std::unique_ptr<Transaction>> g_transactions;
TransactionHandle                         g_nextTransaction = 1;
OperationHandle                           g_nextOperation   = 1;

Transaction* FindTransaction(OwnerId owner, TransactionHandle handle) {
	for (auto& transaction : g_transactions) {
		if (transaction->handle == handle && transaction->owner == owner) return transaction.get();
	}
	return nullptr;
}

void EraseTransaction(const Transaction* transaction) {
	g_transactions.erase(std::remove_if(g_transactions.begin(), g_transactions.end(),
	                                    [transaction](const auto& entry) { return entry.get() == transaction; }),
	                     g_transactions.end());
}

bool HookOk(hooks::Status status) {
	return status == hooks::Status::Ok || status == hooks::Status::NotCreated;
}

// Removes prepared hooks in reverse order. Returns false if any removal failed.
bool RemovePreparedHooks(Transaction& transaction) {
	bool ok = true;
	for (auto it = transaction.ops.rbegin(); it != transaction.ops.rend(); ++it) {
		if (it->kind != OpKind::Hook || !it->prepared) continue;
		if (HookOk(hooks::Remove(it->address, it->link))) {
			it->prepared   = false;
			it->trampoline = nullptr;
		}
		else {
			ok = false;
		}
	}
	return ok;
}

// Puts every operation of a written transaction back: hooks first, then the
// expected bytes of the byte and rel32 operations, both in reverse order.
// Range records are dropped only when everything was restored.
bool RestoreTransaction(Transaction& transaction) {
	const bool hooksOk = RemovePreparedHooks(transaction);
	bool       bytesOk = true;
	for (auto it = transaction.ops.rbegin(); it != transaction.ops.rend(); ++it) {
		if (it->kind == OpKind::Hook) continue;
		if (it->address == nullptr || !memory::WriteProtectedBytes(it->address, it->expected.data(), it->expected.size())) bytesOk = false;
	}
	if (hooksOk && bytesOk) {
		for (Operation& op : transaction.ops) {
			EraseRange(op.token);
			op.token = 0;
		}
	}
	return hooksOk && bytesOk;
}

void SetResult(CommitResult& result, CommitFlags flags, Result code, FailureReason reason, OperationHandle operation) {
	result.flags         = flags;
	result.result        = code;
	result.failureReason = reason;
	result.operation     = operation;
}

// Outcome after a step that changed memory failed: restored, or not.
void FailAfterChange(Transaction& transaction, CommitResult& result, bool restored, FailureReason reason, OperationHandle operation) {
	if (restored) {
		transaction.state = TxState::FailedRestored;
		SetResult(result, CommitFlags::OriginalStateRestored, Result::CommitFailed, reason, operation);
	}
	else {
		transaction.state = TxState::RollbackFailed;
		SetResult(result, CommitFlags::None, Result::RollbackFailed, FailureReason::RollbackFailed, operation);
	}
}

void CommitTransaction(Transaction& transaction, const OwnerInfo& owner, CommitResult& result) {
	auto failUnchanged = [&](Result code, FailureReason reason, OperationHandle operation) {
		transaction.state = TxState::FailedRestored;
		SetResult(result, CommitFlags::OriginalStateRestored, code, reason, operation);
	};

	auto& ops = transaction.ops;
	if (ops.empty()) {
		failUnchanged(Result::InvalidState, FailureReason::EmptyTransaction, InvalidOperationHandle);
		return;
	}
	for (size_t j = 1; j < ops.size(); ++j) {
		for (size_t i = 0; i < j; ++i) {
			if (RangesOverlap(ops[i].rva, ops[i].expected.size(), ops[j].rva, ops[j].expected.size())) {
				failUnchanged(Result::Conflict, FailureReason::Overlap, ops[j].handle);
				return;
			}
		}
	}
	// The first staged operation that overlaps any applied transaction fails.
	for (const Operation& mine : ops) {
		for (const auto& other : g_transactions) {
			if (other.get() == &transaction || (other->state != TxState::Committed && other->state != TxState::RollbackFailed)) continue;
			for (const Operation& theirs : other->ops) {
				if (RangesOverlap(mine.rva, mine.expected.size(), theirs.rva, theirs.expected.size())) {
					failUnchanged(Result::Conflict, FailureReason::Overlap, mine.handle);
					return;
				}
			}
		}
	}

	std::lock_guard lock(PatchMutex());
	const GameImage image = CurrentImage();
	for (Operation& op : ops) {
		const uint64_t size = op.expected.size();
		if (!RangeInImage(image, op.rva, size)) {
			failUnchanged(Result::InvalidArgument, FailureReason::InvalidRange, op.handle);
			return;
		}
		if (OverlapsRange(op.rva, size)) {
			failUnchanged(Result::Conflict, FailureReason::Overlap, op.handle);
			return;
		}
		op.address = image.base + op.rva;
		std::vector<uint8_t> live(size);
		if (!memory::ReadBytes(op.address, live.data(), live.size())) {
			failUnchanged(Result::Unavailable, FailureReason::InvalidRange, op.handle);
			return;
		}
		if (live != op.expected) {
			failUnchanged(Result::ExpectedBytesMismatch, FailureReason::ExpectedBytesMismatch, op.handle);
			return;
		}
		if (op.kind == OpKind::Rel32
		    && BuildRel32Patch(image, op.rva, op.targetRva, static_cast<uint32_t>(size), op.relKind, op.replacement) != nullptr) {
			failUnchanged(Result::InvalidArgument, FailureReason::InvalidRange, op.handle);
			return;
		}
	}

	const bool hasHooks = std::any_of(ops.begin(), ops.end(), [](const Operation& op) { return op.kind == OpKind::Hook; });
	if (hasHooks && !owner.nativeHooks) {
		failUnchanged(Result::Unsupported, FailureReason::NativeHooksRequired, InvalidOperationHandle);
		return;
	}
	for (Operation& op : ops) {
		if (op.kind != OpKind::Hook) continue;
		if (hooks::Create(op.address, op.detour, &op.trampoline, &op.link) != hooks::Status::Ok) {
			op.trampoline = nullptr;
			FailAfterChange(transaction, result, RemovePreparedHooks(transaction), FailureReason::HookPreparationFailed, op.handle);
			return;
		}
		op.prepared = true;
	}

	// Byte operations in order; a failed write puts back the failed one and
	// every earlier one.
	for (size_t i = 0; i < ops.size(); ++i) {
		Operation& op = ops[i];
		if (op.kind == OpKind::Hook) continue;
		if (memory::WriteProtectedBytes(op.address, op.replacement.data(), op.replacement.size())) continue;
		bool restored = true;
		for (size_t k = i + 1; k-- > 0;) {
			if (ops[k].kind == OpKind::Hook) continue;
			if (!memory::WriteProtectedBytes(ops[k].address, ops[k].expected.data(), ops[k].expected.size())) restored = false;
		}
		restored = RemovePreparedHooks(transaction) && restored;
		FailAfterChange(transaction, result, restored, FailureReason::MemoryWriteFailed, op.handle);
		return;
	}

	if (hasHooks) {
		for (const Operation& op : ops) {
			if (op.kind == OpKind::Hook) hooks::QueueEnable(op.address);
		}
		if (hooks::ApplyQueued() != hooks::Status::Ok) {
			FailAfterChange(transaction, result, RestoreTransaction(transaction), FailureReason::HookEnableFailed, InvalidOperationHandle);
			return;
		}
	}

	for (Operation& op : ops) {
		op.token = RegisterRange(transaction.owner, transaction.pluginId.c_str(), op.rva, static_cast<uint32_t>(op.expected.size()),
		                         op.kind == OpKind::Hook, op.trampoline);
		if (op.token == 0) {
			FailAfterChange(transaction, result, RestoreTransaction(transaction), FailureReason::TrackingFailed, op.handle);
			return;
		}
	}

	transaction.state = TxState::Committed;
	SetResult(result, CommitFlags::None, Result::Success, FailureReason::None, InvalidOperationHandle);
}

Result __cdecl BeginTransaction(const D2RL::PluginContext* context, TransactionHandle* transaction) noexcept {
	if (context == nullptr || transaction == nullptr) return Result::InvalidArgument;
	*transaction = InvalidTransactionHandle;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	try {
		std::lock_guard lock(g_mutationMutex);
		auto            record = std::make_unique<Transaction>();
		record->handle         = g_nextTransaction++;
		record->owner          = use.Info().id;
		if (use.Info().pluginId != nullptr) record->pluginId = use.Info().pluginId;
		*transaction = record->handle;
		g_transactions.push_back(std::move(record));
		return Result::Success;
	}
	catch (...) {
		*transaction = InvalidTransactionHandle;
		return Result::Unavailable;
	}
}

Result AppendOperation(const OwnerUse& use, TransactionHandle handle, Operation&& op, OperationHandle* operation) {
	try {
		std::lock_guard    lock(g_mutationMutex);
		Transaction* const transaction = FindTransaction(use.Info().id, handle);
		if (transaction == nullptr) return Result::NotFound;
		if (transaction->state != TxState::Open) return Result::InvalidState;
		op.handle = g_nextOperation++;
		transaction->ops.push_back(std::move(op));
		*operation = transaction->ops.back().handle;
		return Result::Success;
	}
	catch (...) {
		return Result::Unavailable;
	}
}

std::vector<uint8_t> CopyBytes(const void* bytes, uint32_t size) {
	const auto* begin = static_cast<const uint8_t*>(bytes);
	return std::vector<uint8_t>(begin, begin + size);
}

Result __cdecl StageBytePatch(const D2RL::PluginContext* context, TransactionHandle transaction, const BytePatchRequest* request,
                              OperationHandle* operation) noexcept {
	if (context == nullptr || operation == nullptr) return Result::InvalidArgument;
	*operation = InvalidOperationHandle;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	if (request == nullptr || request->structSize < BytePatchRequestRequiredSize) return Result::InvalidArgument;
	if (request->flags != 0 || request->reserved != 0 || request->reserved2 != 0) return Result::Unsupported;
	if (request->expected == nullptr || request->bytes == nullptr || request->expectedSize == 0 || request->size > MaxPatchSize
	    || request->size != request->expectedSize) {
		return Result::InvalidArgument;
	}
	try {
		Operation op;
		op.kind        = OpKind::Bytes;
		op.rva         = request->rva;
		op.expected    = CopyBytes(request->expected, request->expectedSize);
		op.replacement = CopyBytes(request->bytes, request->size);
		return AppendOperation(use, transaction, std::move(op), operation);
	}
	catch (...) {
		return Result::Unavailable;
	}
}

Result __cdecl StageRel32Patch(const D2RL::PluginContext* context, TransactionHandle transaction, const Rel32PatchRequest* request,
                               OperationHandle* operation) noexcept {
	if (context == nullptr || operation == nullptr) return Result::InvalidArgument;
	*operation = InvalidOperationHandle;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	if (request == nullptr || request->structSize < Rel32PatchRequestRequiredSize) return Result::InvalidArgument;
	if (request->flags != 0 || request->reserved != 0) return Result::Unsupported;
	if (request->size < 5 || (request->kind != D2RL::Rel32PatchKind::Jump && request->kind != D2RL::Rel32PatchKind::Call)) return Result::InvalidArgument;
	if (request->expected == nullptr || request->expectedSize != request->size || request->size > MaxPatchSize) return Result::InvalidArgument;
	try {
		Operation op;
		op.kind      = OpKind::Rel32;
		op.rva       = request->rva;
		op.expected  = CopyBytes(request->expected, request->expectedSize);
		op.targetRva = request->targetRva;
		op.relKind   = request->kind;
		return AppendOperation(use, transaction, std::move(op), operation);
	}
	catch (...) {
		return Result::Unavailable;
	}
}

Result __cdecl StageInlineHook(const D2RL::PluginContext* context, TransactionHandle transaction, const InlineHookRequest* request,
                               OperationHandle* operation) noexcept {
	if (context == nullptr || operation == nullptr) return Result::InvalidArgument;
	*operation = InvalidOperationHandle;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	if (request == nullptr || request->structSize < InlineHookRequestRequiredSize) return Result::InvalidArgument;
	if (request->flags != 0 || request->reserved != 0 || request->reserved2 != 0) return Result::Unsupported;
	if (request->expectedSize < 5 || request->expectedSize > MaxPatchSize || request->target == nullptr) return Result::InvalidArgument;
	// The opt-in is checked before the expected bytes are copied, so a null
	// `expected` from a plugin without Native Hooks is Unsupported.
	if (!use.Info().nativeHooks) return Result::Unsupported;
	if (request->expected == nullptr) return Result::InvalidArgument;
	try {
		Operation op;
		op.kind     = OpKind::Hook;
		op.rva      = request->rva;
		op.expected = CopyBytes(request->expected, request->expectedSize);
		op.detour   = request->target;
		return AppendOperation(use, transaction, std::move(op), operation);
	}
	catch (...) {
		return Result::Unavailable;
	}
}

Result __cdecl Commit(const D2RL::PluginContext* context, TransactionHandle handle, CommitResult* result) noexcept {
	if (result == nullptr || result->structSize < CommitResultRequiredSize) return Result::InvalidArgument;
	*result = CommitResult{CommitResultSize, CommitFlags::OriginalStateRestored, Result::CommitFailed, FailureReason::None, InvalidOperationHandle};
	if (context == nullptr) {
		result->result = Result::InvalidArgument;
		return result->result;
	}
	const OwnerUse use(context);
	if (!use.Ok()) {
		result->result = Result::OwnerInactive;
		return result->result;
	}
	try {
		std::lock_guard    lock(g_mutationMutex);
		Transaction* const transaction = FindTransaction(use.Info().id, handle);
		if (transaction == nullptr) {
			result->result = Result::NotFound;
			return result->result;
		}
		if (transaction->state != TxState::Open) {
			const bool unchanged = transaction->state == TxState::FailedRestored || transaction->state == TxState::Closed;
			SetResult(*result, unchanged ? CommitFlags::OriginalStateRestored : CommitFlags::None, Result::InvalidState, FailureReason::None,
			          InvalidOperationHandle);
			return result->result;
		}
		transaction->state = TxState::Committing;
		CommitTransaction(*transaction, use.Info(), *result);
		return result->result;
	}
	catch (...) {
		result->result = Result::Unavailable;
		return result->result;
	}
}

Result __cdecl GetInlineHookOriginal(const D2RL::PluginContext* context, TransactionHandle handle, OperationHandle operation, void** original) noexcept {
	if (context == nullptr || original == nullptr) return Result::InvalidArgument;
	*original = nullptr;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	std::lock_guard          lock(g_mutationMutex);
	const Transaction* const transaction = FindTransaction(use.Info().id, handle);
	if (transaction == nullptr) return Result::NotFound;
	if (transaction->state != TxState::Committed) return Result::InvalidState;
	for (const Operation& op : transaction->ops) {
		if (op.handle != operation) continue;
		if (op.kind != OpKind::Hook) return Result::NotFound;
		*original = op.trampoline;
		return Result::Success;
	}
	return Result::NotFound;
}

Result __cdecl CancelTransaction(const D2RL::PluginContext* context, TransactionHandle handle) noexcept {
	if (context == nullptr) return Result::InvalidArgument;
	const OwnerUse use(context);
	if (!use.Ok()) return Result::OwnerInactive;
	try {
		std::lock_guard    lock(g_mutationMutex);
		Transaction* const transaction = FindTransaction(use.Info().id, handle);
		if (transaction == nullptr) return Result::NotFound;
		if (transaction->state == TxState::Committing || transaction->state == TxState::Committed) return Result::InvalidState;
		if (transaction->state == TxState::RollbackFailed) {
			std::lock_guard patchLock(PatchMutex());
			if (!RestoreTransaction(*transaction)) return Result::RollbackFailed;
		}
		EraseTransaction(transaction);
		return Result::Success;
	}
	catch (...) {
		return Result::Unavailable;
	}
}

}

void MutationQuiesce(OwnerId owner) {
	std::lock_guard mutationLock(g_mutationMutex);
	std::lock_guard patchLock(PatchMutex());
	for (auto it = g_transactions.rbegin(); it != g_transactions.rend(); ++it) {
		Transaction& transaction = **it;
		if (transaction.owner != owner) continue;
		const TxState previous = transaction.state;
		transaction.state      = TxState::Closed;
		if (previous != TxState::Committed && previous != TxState::RollbackFailed) continue;
		if (!RestoreTransaction(transaction)) {
			transaction.state = TxState::RollbackFailed;
			LogMessage(nullptr, LogLevel::Warn, "OpenLoader could not fully restore one mutation transaction during plugin cleanup.");
		}
	}
}

void MutationFinalize(OwnerId owner) {
	std::lock_guard lock(g_mutationMutex);
	g_transactions.erase(std::remove_if(g_transactions.begin(), g_transactions.end(), [owner](const auto& entry) { return entry->owner == owner; }),
	                     g_transactions.end());
}

void MutationReset() {
	std::lock_guard lock(g_mutationMutex);
	g_transactions.clear();
	g_nextTransaction = 1;
	g_nextOperation   = 1;
}

std::vector<uint64_t> MutationStateForTesting() {
	std::lock_guard       lock(g_mutationMutex);
	std::vector<uint64_t> out;
	for (const auto& transaction : g_transactions) {
		out.insert(out.end(), {transaction->handle, transaction->owner, static_cast<uint64_t>(transaction->state), transaction->ops.size()});
		for (const Operation& op : transaction->ops) {
			out.push_back(op.handle);
			out.push_back(static_cast<uint64_t>(op.kind) | (op.prepared ? 0x100u : 0u) | (op.token != 0 ? 0x200u : 0u));
		}
	}
	return out;
}

}

const D2RL::MutationService& MutationServiceTable() {
	static const D2RL::MutationService table{
	    D2RL::MutationServiceSize,
	    D2RL::MutationService::AbiVersion,
	    &detail::BeginTransaction,
	    &detail::StageBytePatch,
	    &detail::StageRel32Patch,
	    &detail::StageInlineHook,
	    &detail::Commit,
	    &detail::GetInlineHookOriginal,
	    &detail::CancelTransaction,
	};
	return table;
}

}
