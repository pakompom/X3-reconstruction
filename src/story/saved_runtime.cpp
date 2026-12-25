#include "runtime.hpp"
#include "save/story_state.hpp"
#include "story/commands/file_commands.hpp"
#include "story/commands/regexp.hpp"
#include "story/native/native_commands.hpp"

#include <algorithm>
#include <bit>
#include <unordered_map>
#include <unordered_set>

namespace x3::story {

template <class T> void HeapDirectory<T>::insert(HeapNode* node, std::optional<std::uint32_t> savedId) {
    if (buckets.empty()) {
        buckets.resize(8);
    }
    HeapNode** link = nullptr;
    auto occupied = [&](std::uint32_t id) {
        link = &slot(id);
        return *link != nullptr;
    };
    if (!savedId) {
        savedId = system::allocateTableKey(cursor, occupied);
        if (!*savedId) {
            throw StoryFormatError("story heap ids exhausted");
        }
    } else if (!*savedId || occupied(*savedId)) {
        throw StoryFormatError("invalid duplicate Story heap id");
    }
    // Allocate before detaching a value that is moving between VMs.
    Buckets grown;
    if (count + 1 >= buckets.size()) {
        grown.resize(4 * buckets.size());
    }
    if (node->releaseEntry) {
        (*node->releaseEntry)(node->id);
    }
    node->id = *savedId;
    node->next = nullptr;
    *link = node;
    ++count;
    system::accountRepresentedAllocation(0, 12);
    // Like X_TableAdd, append before growth and prepend during rehash.
    if (!grown.empty()) {
        for (auto* head : buckets) {
            while (head) {
                auto& dest = grown[head->id & (grown.size() - 1)];
                auto* next = head->next;
                head->next = dest;
                dest = head;
                head = next;
            }
        }
        buckets.swap(grown);
    }
}

namespace {

enum SavedTaskState : std::uint16_t { STORY_TASK_RUNNABLE = 1, STORY_TASK_SUSPENDED = 2 };

using Int = std::int32_t;
using WireTag = save::ValueTag;
using WireValue = save::SavedValue;

template <class T, class Visit> void each(system::HashTable<T>& table, Visit visit) {
    for (Int id = table.nextKey(); id;) {
        auto next = table.nextKey(id);
        visit(id, *table.find(id));
        id = next;
    }
}

template <class T, class Visit> void eachLive(HeapDirectory<T>& directory, Visit visit) {
    for (auto* head : directory.buckets) {
        for (auto* node = head; node; node = node->next) {
            if (node->strong) {
                visit(std::bit_cast<Int>(node->id), HeapRef<T>(HeapView<T>{node}));
            }
        }
    }
}

// Heap walks include keys as well as values, and leave deferred zero arrays unmaterialized.
template <class Visit> void visitContainerCells(const Value& container, Visit visit) {
    if (auto array = container.getIf<ArrayRef>()) {
        if (!(*array)->elements.deferred()) {
            for (auto& cell : (*array)->elements) {
                visit(cell);
            }
        }
    } else {
        container.get<TableRef>()->visitStoredEntries([&](Value& key, Value& value) {
            visit(key);
            visit(value);
        });
    }
}

template <class H, class T>
bool registerHeapValue(const std::shared_ptr<H>& heap, HeapDirectory<T> H::* member, HeapView<T> object,
                       std::optional<std::uint32_t> savedId = {}) {
    if (!object || object.block->registeredWith == heap->memory.get()) {
        return false;
    }
    constexpr bool kIsArray = std::is_same_v<T, Array>;
    constexpr bool kIsTable = std::is_same_v<T, Table>;
    constexpr auto kKind = kIsArray   ? AllocationClass::Array
                           : kIsTable ? AllocationClass::Table
                                      : AllocationClass::String;
    constexpr unsigned kBytes = kIsArray ? 20 : kIsTable ? 24 : 12;
    auto& index = heap.get()->*member;
    if (!index.release) {
        index.release = std::make_shared<std::function<void(std::uint32_t)>>(
            [owner = std::weak_ptr<H>(heap), memory = heap->memory, member](std::uint32_t key) {
                if (auto directory = owner.lock()) {
                    (directory.get()->*member).remove(key);
                }
                memory->release(kKind, kBytes);
            });
    }
    auto* node = static_cast<HeapNode*>(object.block);
    index.insert(node, savedId);
    if constexpr (kIsArray) {
        object->elements.bindMemory(heap->memory.get());
    } else if constexpr (kIsTable) {
        object->bindMemory(heap->memory.get());
    } else {
        object->trackText();
    }
    // Keep the previous StoryMemory alive through bindMemory, even if its VM is gone.
    node->releaseEntry = index.release;
    node->registeredWith = heap->memory.get();
    heap->memory->allocate(kKind, kBytes);
    return true;
}

// SV_Save. Linux 0x080a1690 | Windows 0x004bbd50
WireValue pack(const Value& value) {
    switch (valueTag(value)) {
    case ValueTag::Undefined:
        return {};
    case ValueTag::Null:
        return {WireTag::NullValue, 0};
    case ValueTag::Integer:
        return {WireTag::Integer, std::uint32_t(value.get<Int>())};
    case ValueTag::StaticString:
        return {WireTag::PoolString, value.get<PoolString>().offset};
    case ValueTag::ReturnPC:
        return {WireTag::ReturnAddress, value.get<ReturnAddress>().pc};
    case ValueTag::Quad:
        return {WireTag::Quad, value.get<BoxedWord>().word};
    case ValueTag::Double:
        return WireValue::fromDouble(value.get<double>());
    case ValueTag::User:
        return {WireTag::User, value.get<NativeUserValue>().savedPayload};
    case ValueTag::Array: {
        auto ref = value.get<ArrayRef>();
        return {WireTag::Array, ref ? ref.block->id : 0};
    }

    case ValueTag::Table: {
        auto ref = value.get<TableRef>();
        if (!ref) {
            throw StoryFormatError("saving null Story table");
        }
        return {WireTag::Table, ref.block->id};
    }

    case ValueTag::String: {
        auto ref = value.get<HeapStringRef>();
        if (!ref) {
            throw StoryFormatError("saving null dynamic Story string");
        }
        return {WireTag::String, ref.block->id};
    }

    case ValueTag::Object: {
        auto ref = value.get<ObjectRef>();
        return {WireTag::Object, ref.target ? std::uint32_t(ref.target->id) : UINT32_MAX};
    }
    }
    throw StoryFormatError("unknown runtime value tag");
}

template <class T> HeapRef<T> lookup(HeapDirectory<T>& values, std::uint32_t id) {
    if (!values.buckets.empty()) {
        if (auto* node = values.slot(id); node && node->strong) {
            return HeapView<T>{node};
        }
    }
    throw StoryFormatError("unresolved Story heap reference " + std::to_string(id));
}

struct Directories {
    HeapDirectory<HeapString>& strings;
    HeapDirectory<Array>& arrays;
    HeapDirectory<Table>& tables;
    const Runtime& runtime;

    // SV_Load. Linux 0x080a27d0 | Windows 0x004bce00
    Value unpack(WireValue saved, Value&& previous = {}) const {
        switch (saved.tag) {
        case WireTag::Undefined:
            return {};
        case WireTag::NullValue:
            return NullValue{};
        case WireTag::Integer:
            return std::bit_cast<Int>(saved.bits);
        case WireTag::PoolString:
            return PoolString{saved.bits};
        case WireTag::ReturnAddress:
            return ReturnAddress{saved.bits};
        case WireTag::Array:
            return saved.bits ? lookup(arrays, saved.bits) : ArrayRef{};
        case WireTag::Table:
            return lookup(tables, saved.bits);
        case WireTag::String:
            return lookup(strings, saved.bits);

        case WireTag::Object: {
            if (saved.bits == UINT32_MAX) {
                return ObjectRef{};
            }
            auto* object = runtime.findObject(std::bit_cast<Int>(saved.bits));
            if (!object) {
                throw StoryFormatError("unresolved saved Story object");
            }
            return ObjectRef{object->reference()};
        }

        case WireTag::Quad:
            return BoxedWord{saved.bits, std::uint32_t(saved.asQuad() >> 32)};
        case WireTag::Real:
            return saved.asDouble();
        // ORIGINAL_BEHAVIOR: USER and unknown tags leave the destination's existing value intact.
        default:
            return std::move(previous);
        }
    }
};

// A slot transfer can discard each section as soon as the runtime has consumed it.
// Callers restoring a reusable snapshot keep their records.
template <class T> void releaseRecords(std::vector<T>& records) {
    std::vector<T>().swap(records);
}

// SB_GetRequiredFrameDepth. Linux 0x080a4710 | Windows 0x004beb40
std::size_t requiredDepth(const Runtime& vm, const Task& task) {
    std::size_t depth = 0;
    const auto* type = task.receiver ? task.receiver->type : nullptr;
    auto pc = task.pc;
    for (std::size_t i = task.stack.size(); i-- > 0;) {
        auto ret = task.stack[i].getIf<ReturnAddress>();
        if (!ret) {
            continue;
        }
        auto* method = type ? vm.program().objectSymbolAt(*type, pc) : nullptr;
        if (!method || method->localCount < 0) {
            throw StoryFormatError("invalid patched Story frame");
        }
        depth = std::max(depth, i + 2 + std::size_t(method->localCount) + 4);
        pc = ret->pc;
        if (!pc || i + 1 >= task.stack.size()) {
            break;
        }
        auto obj = task.stack[i + 1].getIf<ObjectRef>();
        if (!obj || !obj->target || !obj->target->alive) {
            break;
        }
        type = obj->target->type;
    }
    return depth;
}

// SB_RelocateSavedPC and task validation in SB_LoadGame. Linux 0x080a47b0, 0x080a2cd0 | Windows 0x004bd050
void patchTask(Runtime& vm, Task& task, const Patch& patch) {
    auto relocate = [&](ProgramCounter old, Opcode lo, Opcode hi) {
        const auto pc = patch.relocate(old, false);
        if (pc < 5 || pc > vm.program().code.size()) {
            throw StoryFormatError("removed saved Story instruction");
        }
        const auto op = static_cast<Opcode>(vm.program().code[pc - 5]);
        if (op < lo || op > hi) {
            throw StoryFormatError("patched Story PC does not follow a call");
        }
        return pc;
    };
    task.pc = relocate(task.pc, Opcode::CallNative, Opcode::CallNative);
    for (auto& cell : task.stack) {
        if (auto ret = cell.getIf<ReturnAddress>(); ret && ret->pc) {
            cell = ReturnAddress{relocate(ret->pc, Opcode::CallRoot, Opcode::CallAtPc)};
        }
    }
    task.growStack(requiredDepth(vm, task));
}

} // namespace

// SV_ArrayAlloc. Linux 0x080b1590 | Windows 0x004c7270
ArrayRef makeArray(std::initializer_list<Value> values) {
    auto array = makeHeapRef<Array>();
    if (auto* vm = Runtime::active_) {
        registerHeapValue(vm->heap_, &Runtime::Heap::arrays, array);
    }
    if (values.size()) {
        array->elements.assign(values);
    }
    return array;
}

// SV_SetTable. Linux 0x080ae090 | Windows 0x004c5d80
TableRef makeTable() {
    auto table = makeHeapRef<Table>();
    if (auto* vm = Runtime::active_) {
        registerHeapValue(vm->heap_, &Runtime::Heap::tables, table);
    }
    return table;
}

// SV_SetString/SV_SetStringN. Linux 0x080ade70, 0x080adf30 | Windows 0x004c5b50, 0x004c5c40
Value makeString(std::string text) {
    auto* vm = Runtime::active_;
    if (!vm) {
        return text;
    }
    auto string = makeHeapRef<HeapString>(std::move(text));
    vm->registerString(string);
    return string;
}

// Temporary text buffers in SE_DispatchNativeCommand and SV_FormatValue.
// Linux 0x080b5960, 0x080b0670 | Windows 0x004c89e0, 0x004c69a0
AllocationStorage<AllocationClass::TemporaryText> temporaryText(std::size_t bytes) {
    AllocationStorage<AllocationClass::TemporaryText> buffer;
    if (auto* vm = Runtime::active_) {
        buffer.bind(vm->memory());
        buffer.add(bytes);
    }
    return buffer;
}

// SV_SetString and SV_SetStringN register each allocation with the active VM.
// Linux 0x080ade70, 0x080adf30 | Windows 0x004c5b50, 0x004c5c40
void Runtime::registerString(const HeapStringRef& string) {
    registerHeapValue(heap_, &Heap::strings, string);
}

// SV_SetArray/SV_SetTable/SV_SetString, X_TableAllocateKey. Linux 0x080ae040, 0x080ae090, 0x080ade70 | Windows 0x004c5d50, 0x004c5d80, 0x004c5b50
void Runtime::registerValue(Value& value) {
    std::vector<Value*> pending;
    auto registerOne = [&](Value& item) {
        if (item.is<std::string>()) {
            item = makeHeapRef<HeapString>(item.takeString());
        }
        if (auto string = item.getIf<HeapStringRef>()) {
            registerString(*string);
            return;
        }
        const auto array = item.getIf<ArrayRef>();
        const auto table = item.getIf<TableRef>();
        if ((array && registerHeapValue(heap_, &Heap::arrays, *array)) ||
            (table && registerHeapValue(heap_, &Heap::tables, *table))) {
            visitContainerCells(item, [&](Value& cell) { pending.push_back(&cell); });
        }
    };
    registerOne(value);
    while (!pending.empty()) {
        auto* item = pending.back();
        pending.pop_back();
        registerOne(*item);
    }
}

// SB_FreeLocation and Story heap cleanup. Linux 0x080a0750 | Windows 0x004babf0
void Runtime::unloadProgram() {
    if (!program_) {
        return;
    }
    each(tasks_, [](Int, TaskHandle& task) {
        task->state = TaskState::Aborted;
        task->queuePosition.reset();
        task->receiver = nullptr;
        task->stack.clear();
        task->freeStorage();
        task->result = {};
        task->onCompletion = {};
    });
    tasks_.clearEntries();
    current_.reset();
    runnable_.clear();
    suspended_.clear();
    auto invalidate = [](ObjectIdentity& object) {
        std::vector<Value>().swap(object.variables);
        object.id = -1;
        object.alive = false;
        object.type = nullptr;
    };
    each(instances_, [&](Int, const auto& object) {
        memory()->release(AllocationClass::ObjectData, kInstanceHeaderBytes);
        if (!object->variables.empty()) {
            memory()->release(AllocationClass::ObjectData, kValueCellBytes * object->variables.size());
        }
        invalidate(*object);
    });
    objectCache_.fill({});
    instances_.clearEntries();
    for (const auto& object : classObjects_) {
        invalidate(*object);
    }
    objectCache_.fill({});
    classObjects_.clear();
    methodCache_.fill({});
    expressionStack_ = {};
    files_->clearLocation();
    regexps_->clearLocation();
    memory()->releaseProgram(program().allocationFootprint, transferredProgram_);
    program_ = nullptr;
    // ORIGINAL_BEHAVIOR: An unload reports surviving heap values but keeps their directories
    // and allocation cursors. References from the client or a cycle survive into the next location.
}

Runtime::~Runtime() {
    unloadProgram();

    // At final shutdown break cycles whose remaining owners are other dying containers.
    // A container explicitly retained by a host caller can still outlive the VM.
    struct Node {
        Value value;
        std::size_t incoming = 0;
        bool external = false;
    };

    std::vector<Node> nodes;
    std::unordered_map<const void*, std::size_t> index;
    auto put = [&](Int, const auto& ref) {
        index.emplace(ref.get(), nodes.size());
        nodes.push_back({Value(ref)});
    };
    eachLive(heap_->arrays, put);
    eachLive(heap_->tables, put);
    auto edges = [&](const Node& node, auto visit) {
        visitContainerCells(node.value, [&](const Value& child) {
            const void* ptr = nullptr;
            if (auto a = child.getIf<ArrayRef>()) {
                ptr = a->get();
            } else if (auto t = child.getIf<TableRef>()) {
                ptr = t->get();
            } else {
                return;
            }
            if (auto it = index.find(ptr); it != index.end()) {
                visit(it->second);
            }
        });
    };
    for (const auto& node : nodes) {
        edges(node, [&](std::size_t i) { ++nodes[i].incoming; });
    }
    std::vector<std::size_t> pending;
    auto protect = [&](std::size_t i) {
        if (!nodes[i].external) {
            nodes[i].external = true;
            pending.push_back(i);
        }
    };
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto a = nodes[i].value.getIf<ArrayRef>();
        auto count = a ? a->use_count() : nodes[i].value.get<TableRef>().use_count();
        if (std::size_t(count) > nodes[i].incoming + 1) {
            protect(i);
        }
    }
    while (!pending.empty()) {
        auto i = pending.back();
        pending.pop_back();
        edges(nodes[i], protect);
    }
    for (auto& node : nodes) {
        if (!node.external) {
            if (auto a = node.value.getIf<ArrayRef>()) {
                (*a)->elements.allocateZeroes(0);
            } else {
                node.value.get<TableRef>()->clear();
            }
        }
    }
}

save::StoryState Runtime::saveState() {
    return captureState(nullptr);
}

bool Runtime::writeState(save::Writer& out) {
    // Keep an ordered list of references for both ARRA passes. Packing each cell only
    // as it reaches the writer avoids duplicating the largest section of a live game.
    std::vector<ArrayRef> arrays;
    auto state = captureState(&arrays);
    auto header = [&](std::size_t i) {
        const auto& a = *arrays[i];
        const auto& cells = a.elements;
        return save::ArrayHeader{arrays[i].block->id, cells.capacity(),
                                 cells.deferred() ? std::uint32_t(cells.size()) : 0,
                                 cells.deferred() ? 0 : cells.size()};
    };
    auto writeCells = [&](save::Writer& writer, std::size_t i) {
        for (const auto& cell : arrays[i]->elements) {
            save::writeValue(writer, pack(cell));
        }
    };
    return save::writeStory(out, state, {arrays.size(), header, writeCells});
}

// SB_SaveGame. Linux 0x080a1930 | Windows 0x004bbe60
save::StoryState Runtime::captureState(std::vector<ArrayRef>* liveArrays) {
    save::StoryState out;
    out.location = program().location;
    out.compileMarker = program().compileMarker;
    // Native handlers may mutate a previously allocated array or table in place.
    // Register values supplied by an external caller as well as bytecode-created values.
    auto registerVariables = [&](ObjectIdentity& object) {
        for (auto& slot : object.variables) {
            registerValue(slot);
        }
    };
    for (const auto& object : classObjects_) {
        registerVariables(*object);
    }
    each(instances_, [&](Int, const auto& object) { registerVariables(*object); });
    each(tasks_, [&](Int, TaskHandle& t) {
        for (auto& slot : t->stack) {
            registerValue(slot);
        }
        registerValue(t->result);
    });
    // Scan every live container exactly once, including cycles outside of object/task variables.
    std::vector<Value> containers;
    containers.reserve(heap_->arrays.count + heap_->tables.count);
    auto collect = [&](Int, const auto& ref) { containers.emplace_back(ref); };
    eachLive(heap_->arrays, collect);
    eachLive(heap_->tables, collect);
    for (const auto& entry : containers) {
        visitContainerCells(entry, [&](Value& cell) { registerValue(cell); });
    }
    releaseRecords(containers);
    out.cursors = {instances_.keyCursor(), heap_->arrays.cursor, heap_->tables.cursor, tasks_.keyCursor(),
                   heap_->strings.cursor};
    out.strings.reserve(heap_->strings.count);
    eachLive(heap_->strings, [&](Int id, const auto& string) {
        out.strings.push_back({std::uint32_t(id), string->text.c_str()});
    });
    if (liveArrays) {
        liveArrays->reserve(heap_->arrays.count);
    } else {
        out.arrays.reserve(heap_->arrays.count);
    }
    eachLive(heap_->arrays, [&](Int id, const auto& array) {
        if (liveArrays) {
            liveArrays->push_back(array);
            return;
        }
        save::SavedArray record{std::uint32_t(id), static_cast<Int>(array->elements.capacity()), {}};
        if (array->elements.deferred()) {
            record.deferredLength = std::uint32_t(array->elements.size());
        } else {
            record.cells.reserve(array->elements.size());
            for (auto& child : array->elements) {
                record.cells.push_back(pack(child));
            }
        }
        out.arrays.push_back(std::move(record));
    });
    out.tables.reserve(heap_->tables.count);
    eachLive(heap_->tables, [&](Int id, const auto& table) {
        save::SavedTable record{std::uint32_t(id), std::uint32_t(table->keyCursor()), {}};
        record.entries.reserve(table->size());
        const Value* key = nullptr;
        for (std::size_t i = 0; i < table->size(); ++i) {
            key = table->nextKey(program(), key);
            const auto* value = key ? table->find(program(), *key) : nullptr;
            // ORIGINAL_DEVIATION: An unmatchable key restarts SV_TableNext indefinitely during a retail save.
            // Raise a Story format error when the key lookup fails.
            if (!value) {
                throw StoryFormatError("unmatchable key in saved Story table");
            }
            record.entries.emplace_back(pack(*key), pack(*value));
        }
        out.tables.push_back(std::move(record));
    });
    auto packObject = [](const ObjectIdentity& object) {
        save::SavedObject record{object.id, object.type->id, {}};
        record.variables.reserve(object.variables.size());
        for (const auto& cell : object.variables) {
            record.variables.push_back(pack(cell));
        }
        return record;
    };
    out.classes.reserve(classObjects_.size());
    for (const auto& object : classObjects_) {
        out.classes.push_back(packObject(*object));
    }
    out.instances.reserve(instances_.count());
    each(instances_, [&](Int, const auto& object) { out.instances.push_back(packObject(*object)); });
    out.tasks.reserve(tasks_.count());
    each(tasks_, [&](Int id, TaskHandle& task) {
        save::SavedTask record;
        record.id = id;
        record.taskField0c = task->taskField0c;
        record.stackCapacity = Int(task->capacity);
        record.stackIndex = -Int(task->stack.size());
        record.pc = task->pc;
        record.callbackGroup = task->caller.group;
        record.callbackCookie = task->caller.cookie;
        record.resultKind = task->caller.resultKind;
        record.state =
            task->state == TaskState::WaitingForNative ? STORY_TASK_SUSPENDED : STORY_TASK_RUNNABLE;
        record.currentObject = task->object;
        record.stack.reserve(task->stack.size());
        for (auto it = task->stack.rbegin(); it != task->stack.rend(); ++it) {
            record.stack.push_back(pack(*it));
        }
        out.tasks.push_back(std::move(record));
    });
    return out;
}

// SB_LoadGame, following the location load and version-4 STOR read. Linux 0x080a2cd0 | Windows 0x004bd050
bool Runtime::restoreState(save::StoryState state, const RestoredCompletion& externalReply) {
    Runtime next(program(), false);
    Activation restoreHeap(next);
    {
        AllocationStorage<AllocationClass::TemporaryText> locationName;
        locationName.bind(next.memory());
        locationName.add(state.location.size() + 1);
    }
    next.tasks_ = tasks_.emptyWithSameLayout();
    next.instances_ = instances_.emptyWithSameLayout();
    next.heap_->arrays.buckets.resize(heap_->arrays.buckets.size());
    next.heap_->tables.buckets.resize(heap_->tables.buckets.size());
    next.heap_->strings.buckets.resize(heap_->strings.buckets.size());
    // Keep forward references alive in save order and resolve IDs through the VM's own directories.
    // A second set of hash tables would duplicate millions of entries in a large universe.
    Directories directory{next.heap_->strings, next.heap_->arrays, next.heap_->tables, next};
    std::vector<HeapStringRef> strings;
    std::vector<ArrayRef> arrays;
    std::vector<TableRef> tables;
    const Patch* patch = nullptr;
    if (program().compileMarker != state.compileMarker) {
        auto p = program().patches.find(state.compileMarker ? state.compileMarker : 1);
        if (p == program().patches.end()) {
            return false;
        }
        patch = &p->second;
    }
    try {
        // ORIGINAL_BEHAVIOR: Empty INST and TASK sections skip their cursor assignment.
        if (!state.instances.empty()) {
            next.instances_.setKeyCursor(state.cursors.instance);
        }
        if (!state.tasks.empty()) {
            next.tasks_.setKeyCursor(state.cursors.task);
        }
        next.heap_->strings.cursor = system::normalizeTableCursor(state.cursors.string);
        next.heap_->arrays.cursor = system::normalizeTableCursor(state.cursors.array);
        next.heap_->tables.cursor = system::normalizeTableCursor(state.cursors.table);
        strings.reserve(state.strings.size());
        for (auto& record : state.strings) {
            auto s = makeHeapRef<HeapString>(std::move(record.text));
            registerHeapValue(next.heap_, &Heap::strings, s, record.id);
            strings.push_back(std::move(s));
        }
        releaseRecords(state.strings);
        arrays.reserve(state.arrays.size());
        for (const auto& record : state.arrays) {
            auto a = makeHeapRef<Array>();
            registerHeapValue(next.heap_, &Heap::arrays, a, record.id);
            arrays.push_back(std::move(a));
        }
        tables.reserve(state.tables.size());
        for (const auto& record : state.tables) {
            auto t = makeHeapRef<Table>();
            t->restoreKeyCursor(std::bit_cast<Int>(record.lastIntegerKey));
            registerHeapValue(next.heap_, &Heap::tables, t, record.id);
            tables.push_back(std::move(t));
        }
        for (const auto& inst : state.instances) {
            if (inst.id >= -1 || next.instances_.contains(~inst.id)) {
                throw StoryFormatError("invalid saved instance id");
            }
            const auto* type = program().findClass(inst.classId);
            if (!type) {
                throw StoryFormatError("missing saved class");
            }
            next.instances_.add(~inst.id, ObjectIdentity::create(inst.id, type));
            next.memory()->allocate(AllocationClass::ObjectData, kInstanceHeaderBytes);
        }
        // Allocate live cells as we release each saved buffer. All IDs are already valid,
        // so cycles and references to arrays later in the file need no special handling.
        for (std::size_t n = 0; n < arrays.size(); ++n) {
            auto& record = state.arrays[n];
            auto& cells = arrays[n]->elements;
            if (record.deferredLength) {
                if (!record.cells.empty()) {
                    throw StoryFormatError("saved deferred array also has values");
                }
                cells.allocateZeroes(record.deferredLength);
            } else {
                cells.resize(record.cells.size(), Value{});
            }
            // ORIGINAL_BUG: SB_LoadGame compares against the signed size. A deferred
            // array can retain a capacity below its absolute length, even a negative one.
            const auto wireSize = record.deferredLength ? std::bit_cast<Int>(0u - record.deferredLength)
                                                        : static_cast<Int>(record.cells.size());
            cells.restoreCapacity(std::max(wireSize, record.capacity));
            for (std::size_t i = 0; i < record.cells.size(); ++i) {
                cells[i] = directory.unpack(record.cells[i]);
            }
            releaseRecords(record.cells);
        }
        releaseRecords(state.arrays);
        for (std::size_t n = 0; n < tables.size(); ++n) {
            auto& record = state.tables[n];
            auto& t = *tables[n];
            for (const auto& [k, v] : record.entries) {
                auto key = directory.unpack(k);
                t.add(program(), key, directory.unpack(v));
            }
            releaseRecords(record.entries);
        }
        releaseRecords(state.tables);
        auto restoreVariables = [&](const save::SavedObject& record, bool instance) {
            auto* object = next.findObject(record.id);
            const auto* cls = object->type;
            auto& slots = object->variables;
            // Instance defaults are compiled initializers, independently of saved class-object values.
            if (instance) {
                slots = instantiateVariables(*cls);
                if (!slots.empty()) {
                    next.memory()->allocate(AllocationClass::ObjectData, kValueCellBytes * slots.size());
                }
            }
            std::vector<const Class*> lineage;
            for (auto* c = cls; c; c = program().findClass(c->parentId)) {
                lineage.push_back(c);
            }
            std::size_t saved = 0;
            for (auto it = lineage.rbegin(); it != lineage.rend(); ++it) {
                auto& level = **it;
                for (std::size_t i = 0; i < level.ownVariables.size(); ++i) {
                    if (patch && level.ownVariables[i].introducedAt > patch->compileMarker) {
                        continue;
                    }
                    if (saved == record.variables.size()) {
                        if (instance) {
                            throw StoryFormatError("saved instance is short of variables");
                        }
                        return;
                    }
                    auto& slot = slots.at(level.inheritedVariableCount + i);
                    slot = directory.unpack(record.variables[saved++], std::move(slot));
                }
                if (instance && saved == record.variables.size()) {
                    // ORIGINAL_BEHAVIOR: SB_LoadGame stops at this class boundary. Fields added
                    // in unvisited subclasses keep the zero tag (Undefined, which tests true).
                    std::fill(slots.begin() + level.initialVariables.size(), slots.end(), Value{});
                    return;
                }
            }
            if (saved != record.variables.size()) {
                throw StoryFormatError("extra saved object variables");
            }
        };
        auto nextClass = program().classes.begin();
        for (const auto& cls : state.classes) {
            while (nextClass != program().classes.end() && nextClass->id != cls.id) {
                ++nextClass;
            }
            if (nextClass == program().classes.end() || cls.id != cls.classId) {
                throw StoryFormatError("saved static class absent or out of order");
            }
            restoreVariables(cls, false);
            ++nextClass;
        }
        for (auto& inst : state.instances) {
            restoreVariables(inst, true);
        }
        releaseRecords(state.classes);
        releaseRecords(state.instances);
        for (const auto& record : state.tasks) {
            if (record.state != 1 && record.state != 2) {
                continue;
            }
            const auto capacity =
                Task::roundedStackSlots(std::max(record.stackCapacity, std::int32_t(Task::kStackGrowth)));
            if (record.stack.size() > capacity ||
                -std::int64_t(record.stackIndex) != std::int64_t(record.stack.size())) {
                throw StoryFormatError("invalid saved task stack");
            }
            auto task = std::make_shared<Task>();
            task->id = record.id;
            task->taskField0c = record.taskField0c;
            task->allocateStack(next.memory(), capacity);
            task->pc = record.pc;
            task->caller = {record.callbackGroup, record.callbackCookie, record.resultKind};
            task->setReceiver(next.findObject(record.currentObject));
            for (auto it = record.stack.rbegin(); it != record.stack.rend(); ++it) {
                task->stack.push_back(directory.unpack(*it));
            }
            if (patch) {
                patchTask(next, *task, *patch);
            }
            task->state =
                record.state == STORY_TASK_RUNNABLE ? TaskState::Ready : TaskState::WaitingForNative;
            if (task->caller.group) {
                if (externalReply && task->caller.group != NativeGroup::SE) {
                    task->onCompletion = [externalReply, caller = task->caller](TaskState state,
                                                                                const Value& value) {
                        externalReply(caller, state, value);
                    };
                } else {
                    task->onCompletion = callerCompletion(task->caller);
                }
            }
            if (!next.tasks_.add(task->id, task)) {
                throw StoryFormatError("invalid saved task id");
            }
            auto& queue = record.state == STORY_TASK_RUNNABLE ? next.runnable_ : next.suspended_;
            task->queuePosition = queue.insert(queue.end(), task);
        }
        releaseRecords(state.tasks);
    } catch (const StoryFormatError&) {
        // Break cycles in the private, partially restored graph before dropping its directories.
        for (auto& a : arrays) {
            a->elements.allocateZeroes(0);
        }
        for (auto& t : tables) {
            t->clear();
        }
        return false;
    }
    each(tasks_, [&](Int, TaskHandle& task) {
        task->state = TaskState::Aborted;
        task->receiver = nullptr;
        task->onCompletion = {};
        task->queuePosition.reset();
    });
    classObjects_.swap(next.classObjects_);
    std::swap(instances_, next.instances_);
    objectCache_.fill({});
    next.objectCache_.fill({});
    std::swap(tasks_, next.tasks_);
    next.memory()->commitRestore(*memory(), program().allocationFootprint);
    next.transferredProgram_ = true;
    heap_.swap(next.heap_);
    runnable_.swap(next.runnable_);
    suspended_.swap(next.suspended_);
    current_.reset();
    expressionStack_ = {};
    return true;
}

} // namespace x3::story
