#ifndef KOBROWSE_CAN_SUSPEND_ELF_H
#define KOBROWSE_CAN_SUSPEND_ELF_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <cstdint>
#include <cstring>
#include <string>

extern "C" int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *, size_t, void *), void *data);

#if defined(__LP64__)
#define KOBROWSE_ELF_R_SYM(info) ((info) >> 32)
#else
#define KOBROWSE_ELF_R_SYM(info) ((info) >> 8)
#endif

struct ModuleRange {
    uintptr_t begin;
    uintptr_t end;
};

inline ModuleRange objectRange(const struct dl_phdr_info *info) {
    ModuleRange range = { 0, 0 };
    if (!info) return range;
    uintptr_t low = ~static_cast<uintptr_t>(0), high = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type != PT_LOAD) continue;
        const uintptr_t begin = info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
        const uintptr_t end = begin + info->dlpi_phdr[i].p_memsz;
        if (begin < low) low = begin;
        if (end > high) high = end;
    }
    if (high > low) { range.begin = low; range.end = high; }
    return range;
}

inline const char *callerModuleFromRanges(const void *address,
                                          const ModuleRange &nickelRange,
                                          const ModuleRange &kobaltRange) {
    const uintptr_t at = reinterpret_cast<uintptr_t>(address);
    if (at && at >= nickelRange.begin && at < nickelRange.end) return "nickel";
    if (at && at >= kobaltRange.begin && at < kobaltRange.end) return "kobalt";
    return "other";
}

struct JmpRelTable {
    const ElfW(Sym) *symtab;
    const char *strtab;
    const ElfW(Rel) *jmp; // ElfW(Rela) shares r_offset and r_info prefix with ElfW(Rel).
    size_t size;
    size_t entry;
};

inline uintptr_t dynamicAddress(const struct dl_phdr_info *info, ElfW(Addr) ptr) {
    if (!ptr) return 0;
    return ptr < info->dlpi_addr ? static_cast<uintptr_t>(info->dlpi_addr + ptr)
                                 : static_cast<uintptr_t>(ptr);
}

inline bool readJmpRelTable(const struct dl_phdr_info *info, JmpRelTable &table) {
    table = { nullptr, nullptr, nullptr, 0, 0 };
    if (!info) return false;
    const ElfW(Dyn) *dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type != PT_DYNAMIC) continue;
        dyn = reinterpret_cast<const ElfW(Dyn) *>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
        break;
    }
    if (!dyn) return false;
    ElfW(Xword) pltRelKind = 0;
    size_t relEnt = 0, relaEnt = 0;
    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
        case DT_SYMTAB:
            table.symtab = reinterpret_cast<const ElfW(Sym) *>(dynamicAddress(info, dyn->d_un.d_ptr));
            break;
        case DT_STRTAB:
            table.strtab = reinterpret_cast<const char *>(dynamicAddress(info, dyn->d_un.d_ptr));
            break;
        case DT_JMPREL:
            table.jmp = reinterpret_cast<const ElfW(Rel) *>(dynamicAddress(info, dyn->d_un.d_ptr));
            break;
        case DT_PLTRELSZ: table.size = dyn->d_un.d_val; break;
        case DT_PLTREL: pltRelKind = dyn->d_un.d_val; break;
        case DT_RELENT: relEnt = dyn->d_un.d_val; break;
        case DT_RELAENT: relaEnt = dyn->d_un.d_val; break;
        default: break;
        }
    }
    if (pltRelKind == DT_RELA) table.entry = relaEnt ? relaEnt : sizeof(ElfW(Rela));
    else if (pltRelKind == DT_REL) table.entry = relEnt ? relEnt : sizeof(ElfW(Rel));
    else table.entry = relEnt ? relEnt : relaEnt;
    return table.symtab && table.strtab && table.jmp && table.entry && (table.size % table.entry == 0);
}

inline void **slotOfSymbol(const struct dl_phdr_info *info, const char *symbol) {
    if (!symbol || !symbol[0]) return nullptr;
    JmpRelTable table;
    if (!readJmpRelTable(info, table)) return nullptr;
    for (size_t offset = 0; offset + table.entry <= table.size; offset += table.entry) {
        const ElfW(Rel) *rel = reinterpret_cast<const ElfW(Rel) *>(
            reinterpret_cast<const char *>(table.jmp) + offset);
        const char *name = table.strtab + table.symtab[KOBROWSE_ELF_R_SYM(rel->r_info)].st_name;
        if (std::strcmp(name, symbol)) continue;
        return reinterpret_cast<void **>(info->dlpi_addr + rel->r_offset);
    }
    return nullptr;
}

struct CanSuspendObjectQuery {
    uintptr_t address;
    const char *symbol;
    bool found;
    ModuleRange nickelRange;
    bool kobaltFound;
    ModuleRange kobaltRange;
    void **slot;
};

inline int findCanSuspendObjectCallback(struct dl_phdr_info *info, size_t, void *data) {
    CanSuspendObjectQuery *query = static_cast<CanSuspendObjectQuery *>(data);
    const ModuleRange range = objectRange(info);
    const char *name = info->dlpi_name ? info->dlpi_name : "";
    const char *slash = std::strrchr(name, '/');
    if (!std::strncmp(slash ? slash + 1 : name, "libkobalt", 9) && range.end > range.begin) {
        query->kobaltFound = true;
        query->kobaltRange = range;
    }
    if (query->found || !query->address || query->address < range.begin || query->address >= range.end)
        return 0;
    query->found = true;
    query->nickelRange = range;
    query->slot = slotOfSymbol(info, query->symbol);
    return 0;
}

inline CanSuspendObjectQuery lookupCanSuspendSlot(void *nativeFunction, const char *symbol) {
    CanSuspendObjectQuery query = {
        reinterpret_cast<uintptr_t>(nativeFunction), symbol,
        false, { 0, 0 }, false, { 0, 0 }, nullptr
    };
    dl_iterate_phdr(findCanSuspendObjectCallback, &query);
    return query;
}

inline std::string describeSlotOwnerStd(void *owner, void *nativeFunction) {
    if (!owner) return "none";
    if (owner == nativeFunction) return "native";
    Dl_info info;
    if (!dladdr(owner, &info) || !info.dli_fname) return "unknown";
    const char *slash = std::strrchr(info.dli_fname, '/');
    std::string text(slash ? slash + 1 : info.dli_fname);
    if (info.dli_sname) {
        text += ':';
        text += info.dli_sname;
    }
    return text;
}

struct DescribeSlotsContext {
    const char *symbol;
    void *selfHook;
    void *nativeFunction;
    bool kobaltFound;
    ModuleRange kobaltRange;
    std::string text;
};

inline int describeSlotsInObjectCallback(struct dl_phdr_info *info, size_t, void *data) {
    DescribeSlotsContext *ctx = static_cast<DescribeSlotsContext *>(data);
    const char *name = info->dlpi_name ? info->dlpi_name : "";
    if (!name[0]) return 0;
    const char *slash = std::strrchr(name, '/');
    const char *base = slash ? slash + 1 : name;
    if (!std::strncmp(base, "libkobalt", 9)) {
        const ModuleRange range = objectRange(info);
        if (range.end > range.begin) {
            ctx->kobaltFound = true;
            ctx->kobaltRange = range;
        }
    }
    void **slot = slotOfSymbol(info, ctx->symbol);
    if (!slot) return 0;
    const void *owner = *slot;
    const char *kind = !owner ? "empty"
                     : owner == ctx->selfHook ? "self"
                     : owner == ctx->nativeFunction ? "native" : "foreign";
    if (!ctx->text.empty()) ctx->text += ", ";
    ctx->text += base;
    ctx->text += '=';
    ctx->text += kind;
    return 0;
}

inline std::string describeCanSuspendSlotsStd(const char *symbol, void *selfHook,
                                              void *nativeFunction,
                                              ModuleRange *kobaltRangeOut = nullptr) {
    DescribeSlotsContext ctx = { symbol, selfHook, nativeFunction, false, { 0, 0 }, std::string() };
    dl_iterate_phdr(describeSlotsInObjectCallback, &ctx);
    if (kobaltRangeOut && ctx.kobaltFound) *kobaltRangeOut = ctx.kobaltRange;
    return ctx.text.empty() ? std::string("none") : ctx.text;
}

#endif
