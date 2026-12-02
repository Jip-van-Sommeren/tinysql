#pragma once

#include <string>
#include <vector>
#include <array>
#include <cstddef>
#include <cstdint>
#include <variant>
#include <optional>
#include <filesystem>
#include <fstream>
#include <compare>
#include <format>
#include "db_types.h"

constexpr size_t PAGE_SIZE = 4096;
constexpr std::uint16_t HeaderFormatVersion = 2;

struct FixedColumnStorage
{
    uint32_t offset;
    uint32_t size;
};

struct VarColumnStorage
{
    std::uint32_t varIndex;
};

enum class ColumnStorageKind : std::uint8_t
{
    Fixed = 1,
    Variable = 2
};

using ColumnStorage = std::variant<FixedColumnStorage, VarColumnStorage>;

struct Column
{
    std::string name;
    DataType type;
    std::optional<std::uint32_t> maxLength;
    std::optional<std::uint8_t> precision;
    std::optional<std::uint8_t> scale;
    bool nullable;
    std::uint32_t columnIndex;
    // Constraint constraint;
    ColumnStorage storage;
};

struct Row
{
    std::vector<Value> values;
};

struct RowId
{
    PageId pageId;
    std::uint16_t slotIndex;

    auto operator<=>(const RowId &) const = default;
};

struct LocatedRow
{
    RowId id;
    Row row;
};

enum class PageType : uint8_t
{
    DataPage = 1,
    IndexPage = 2,
    OverflowPage = 3,
    FreePage = 4,
    HeaderPage = 5,
    IndexHeaderPage = 6
};

enum class DbType
{
    Table = 1,
    Index = 2
};

struct PageHeader
{
    uint32_t pageId;
    PageType pageType;
    uint16_t slotCount;
    uint16_t freeSpaceStart;
    uint16_t freeSpaceEnd;
    uint32_t nextPageId; // 0 could mean "no next page"
};

namespace PageHeaderLayout
{
    constexpr std::size_t PageId = 0;         // uint32
    constexpr std::size_t PageType = 4;       // uint8
    constexpr std::size_t Reserved = 5;       // uint8
    constexpr std::size_t SlotCount = 6;      // uint16
    constexpr std::size_t FreeSpaceStart = 8; // uint16
    constexpr std::size_t FreeSpaceEnd = 10;  // uint16
    constexpr std::size_t NextPageId = 12;    // uint32

    constexpr std::size_t Size = 16;
}

struct HeaderPage
{
    std::string magic = "MYDB";
    uint16_t version = HeaderFormatVersion;
    uint32_t pageSize = PAGE_SIZE;
    std::string tableName;
    std::vector<Column> columns;
    std::vector<BoundConstraint> constraints;

    uint64_t totalRowCount = 0;
    uint32_t firstDataPageId = 1;
    uint32_t lastDataPageId = 1;
    uint32_t nextUnusedPageId = 2;

    static constexpr PageType type() noexcept
    {
        return PageType::HeaderPage;
    }
};

struct IndexHeaderPage
{
    std::string magic = "MYIX";
    std::uint16_t version = HeaderFormatVersion;
    std::uint32_t pageSize = PAGE_SIZE;

    std::string indexName;
    std::string tableName;
    std::vector<ColumnId> keyColumns; // In index-key order
    std::vector<Column> columns;
    bool unique = false;

    PageId rootPageId = 1;
    PageId nextUnusedPageId = 2;

    static constexpr PageType type() noexcept
    {
        return PageType::IndexHeaderPage;
    }
};

struct CreateIndexPayload
{
    std::string indexName;
    std::string tableName;
    std::string magic;
    std::vector<ColumnId> keyColumns; // In index-key order
    std::vector<Column> columns;
    bool unique;
};

struct CreateTablePayload
{
    std::string tableName;
    std::string magic;
    std::vector<Column> columns;
    std::vector<BoundConstraint> constraints;
};

// [PageHeader][slots...][free space...][row payload bytes...]
enum class SlotFlag : std::uint16_t
{
    Deleted = 1u << 0,
    Moved = 1u << 1,
    Overflow = 1u << 2
};

inline std::uint16_t toMask(SlotFlag flag)
{
    return static_cast<std::uint16_t>(flag);
}

struct Slot
{
    std::uint16_t offset;
    std::uint16_t size;
    std::uint16_t flags = 0;

    void set(SlotFlag flag)
    {
        flags |= toMask(flag);
    }

    void clear(SlotFlag flag)
    {
        flags &= static_cast<std::uint16_t>(~toMask(flag));
    }

    bool has(SlotFlag flag) const
    {
        return (flags & toMask(flag)) != 0;
    }
};

struct RowEntry
{
    uint16_t slotIndex;
    Row row;
};

struct DataPage
{
    std::vector<Slot> slots;
    std::vector<RowEntry> rows;
    static constexpr PageType type() noexcept
    {
        return PageType::DataPage;
    }
};

struct IndexPageHeader
{
    std::uint16_t level;     // 0 = leaf; higher = internal
    std::uint16_t flags;     // Reserved initially
    PageId firstChildPageId; // Internal pages only

    static constexpr std::size_t serializedSize() noexcept
    {
        return sizeof(level) + sizeof(flags) + sizeof(firstChildPageId);
    }
};

struct RowSchema
{
    std::vector<Column> columns;
};

struct LeafIndexEntry
{
    Row key;
    // LocatedRow key;
    RowId rowId;
    std::size_t serializedSize(const RowSchema &schema) const;
};

struct InternalIndexEntry
{
    // Lower bound for this child's range. It remains valid after deletion
    // even when the boundary key itself is no longer present in the leaves.
    Row separatorKey;
    RowId separatorRowId;
    PageId pageId;

    std::size_t serializedSize(const RowSchema &schema) const;
};

using IndexEntry = std::variant<
    std::vector<LeafIndexEntry>,
    std::vector<InternalIndexEntry>>;

struct IndexPage
{
    IndexPageHeader header;
    IndexEntry entries;
    std::vector<Slot> slots;
    static constexpr PageType type() noexcept
    {
        return PageType::IndexPage;
    }
};

using PageData = std::variant<HeaderPage, DataPage, IndexPage, IndexHeaderPage>;

struct Page
{
    PageHeader header;
    PageData data;
    std::uint32_t pageId() const
    {
        return header.pageId;
    }
    std::uint16_t slotCount() const
    {
        return header.slotCount;
    }
    std::uint32_t nextPageId() const
    {
        return header.nextPageId;
    }
};

// In-memory coverage only: an offset belongs to exactly one statement journal.
struct JournalCoverage
{
    std::uint64_t generation = 0;
    std::uint64_t end = 0;
};

struct PageFrame
{
    std::uint32_t pageId;
    Page page;
    bool dirty = false;
    std::uint32_t pinCount = 0;
    JournalCoverage coverage{};
};

struct FreePageHeader
{
    PageType type;              // FreePage
    std::uint32_t nextFreePage; // linked list
};

struct RawPage
{
    std::array<std::byte, PAGE_SIZE> bytes{};

    constexpr std::size_t size() const noexcept
    {
        return bytes.size();
    }

    std::byte *data() noexcept
    {
        return bytes.data();
    }

    const std::byte *data() const noexcept
    {
        return bytes.data();
    }

    auto begin() noexcept
    {
        return bytes.begin();
    }

    auto begin() const noexcept
    {
        return bytes.begin();
    }

    auto end() noexcept
    {
        return bytes.end();
    }

    auto end() const noexcept
    {
        return bytes.end();
    }

    std::byte &operator[](std::size_t index)
    {
        return bytes[index];
    }

    const std::byte &operator[](std::size_t index) const
    {
        return bytes[index];
    }
};
