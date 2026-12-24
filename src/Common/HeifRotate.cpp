// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

#include "HeifRotate.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace parity::heif
{
    namespace
    {
        struct Refused
        {
            const char* reason;
        };

        [[noreturn]] void Refuse(const char* reason)
        {
            throw Refused{reason};
        }

        constexpr uint32_t FourCc(const char (&text)[5])
        {
            return (uint32_t(uint8_t(text[0])) << 24) | (uint32_t(uint8_t(text[1])) << 16) |
                   (uint32_t(uint8_t(text[2])) << 8) | uint32_t(uint8_t(text[3]));
        }

        uint64_t ReadBig(std::span<const uint8_t> data, size_t offset, size_t bytes)
        {
            if (offset > data.size() || bytes > data.size() - offset)
            {
                Refuse("box ends early");
            }
            uint64_t value = 0;
            for (size_t i = 0; i < bytes; ++i)
            {
                value = (value << 8) | data[offset + i];
            }
            return value;
        }

        void WriteBig(std::vector<uint8_t>& data, size_t offset, size_t bytes, uint64_t value)
        {
            for (size_t i = 0; i < bytes; ++i)
            {
                data[offset + bytes - 1 - i] = static_cast<uint8_t>(value >> (8 * i));
            }
        }

        void AppendBig(std::vector<uint8_t>& data, size_t bytes, uint64_t value)
        {
            for (size_t i = bytes; i > 0; --i)
            {
                data.push_back(static_cast<uint8_t>(value >> (8 * (i - 1))));
            }
        }

        struct Box
        {
            uint32_t type = 0;
            size_t start = 0;  // of the box
            size_t header = 0; // size of size, type (and largesize)
            size_t end = 0;
            bool large = false;

            [[nodiscard]] size_t Content() const noexcept
            {
                return start + header;
            }
        };

        // The boxes in data[begin, end).
        std::vector<Box> Children(std::span<const uint8_t> data, size_t begin, size_t end)
        {
            std::vector<Box> boxes;
            size_t position = begin;
            while (position < end)
            {
                if (end - position < 8)
                {
                    Refuse("box ends early");
                }
                Box box;
                box.start = position;
                uint64_t size = ReadBig(data, position, 4);
                box.type = static_cast<uint32_t>(ReadBig(data, position + 4, 4));
                box.header = 8;
                if (size == 1)
                {
                    size = ReadBig(data, position + 8, 8);
                    box.header = 16;
                    box.large = true;
                }
                else if (size == 0)
                {
                    size = end - position;
                }
                if (size < box.header || size > end - position)
                {
                    Refuse("invalid box size");
                }
                box.end = position + static_cast<size_t>(size);
                boxes.push_back(box);
                position = box.end;
                if (boxes.size() > 100000)
                {
                    Refuse("too many boxes");
                }
            }
            return boxes;
        }

        const Box* Find(const std::vector<Box>& boxes, uint32_t type)
        {
            const Box* found = nullptr;
            for (const Box& box : boxes)
            {
                if (box.type == type)
                {
                    if (found != nullptr)
                    {
                        Refuse("duplicate box");
                    }
                    found = &box;
                }
            }
            return found;
        }

        // A transformation as an element of the dihedral group: first rotate 'quarter' turns
        // anticlockwise (irot), then mirror about the vertical axis if 'mirrored' (imir axis 0).
        struct Transform
        {
            int quarter = 0;
            bool mirrored = false;

            // Applies an anticlockwise rotation after this transformation.
            void Rotate(int turns)
            {
                quarter = ((mirrored ? quarter - turns : quarter + turns) % 4 + 4) % 4;
            }

            // Applies a mirror after this transformation; 'horizontalAxis' flips top and bottom.
            void Mirror(bool horizontalAxis)
            {
                if (horizontalAxis)
                {
                    Rotate(2); // a top-bottom flip is a left-right flip after a half turn
                }
                mirrored = !mirrored;
            }
        };

        struct Association
        {
            bool essential;
            uint16_t index; // 1-based into ipco
        };

        struct Ipma
        {
            uint8_t version = 0;
            uint32_t flags = 0;
            std::vector<std::pair<uint32_t, std::vector<Association>>> entries;
        };

        Ipma ParseIpma(std::span<const uint8_t> data, const Box& box)
        {
            Ipma ipma;
            size_t position = box.Content();
            ipma.version = static_cast<uint8_t>(ReadBig(data, position, 1));
            ipma.flags = static_cast<uint32_t>(ReadBig(data, position + 1, 3));
            position += 4;
            const uint64_t count = ReadBig(data, position, 4);
            position += 4;
            if (count > (box.end - position) / 3)
            {
                Refuse("invalid ipma");
            }
            const size_t idBytes = ipma.version < 1 ? 2 : 4;
            const size_t indexBytes = (ipma.flags & 1) != 0 ? 2 : 1;
            for (uint64_t i = 0; i < count; ++i)
            {
                const auto item = static_cast<uint32_t>(ReadBig(data, position, idBytes));
                position += idBytes;
                const auto associations = static_cast<size_t>(ReadBig(data, position, 1));
                position += 1;
                std::vector<Association> list;
                for (size_t a = 0; a < associations; ++a)
                {
                    const auto value = static_cast<uint32_t>(ReadBig(data, position, indexBytes));
                    position += indexBytes;
                    const uint32_t essentialBit = indexBytes == 2 ? 0x8000u : 0x80u;
                    list.push_back({(value & essentialBit) != 0, static_cast<uint16_t>(value & (essentialBit - 1))});
                }
                if (position > box.end)
                {
                    Refuse("invalid ipma");
                }
                ipma.entries.emplace_back(item, std::move(list));
            }
            return ipma;
        }

        std::vector<uint8_t> WriteIpma(const Ipma& ipma)
        {
            bool wide = (ipma.flags & 1) != 0;
            for (const auto& [item, list] : ipma.entries)
            {
                if (list.size() > 255)
                {
                    Refuse("too many properties");
                }
                for (const Association& association : list)
                {
                    wide = wide || association.index > 127;
                }
            }
            std::vector<uint8_t> out;
            AppendBig(out, 4, 0); // size, set below
            AppendBig(out, 4, FourCc("ipma"));
            AppendBig(out, 1, ipma.version);
            AppendBig(out, 3, (ipma.flags & ~1u) | (wide ? 1u : 0u));
            AppendBig(out, 4, ipma.entries.size());
            for (const auto& [item, list] : ipma.entries)
            {
                if (ipma.version < 1 && item > 0xFFFF)
                {
                    Refuse("invalid item id");
                }
                AppendBig(out, ipma.version < 1 ? 2 : 4, item);
                AppendBig(out, 1, list.size());
                for (const Association& association : list)
                {
                    if (wide)
                    {
                        AppendBig(out, 2, (association.essential ? 0x8000u : 0u) | association.index);
                    }
                    else
                    {
                        AppendBig(out, 1, (association.essential ? 0x80u : 0u) | association.index);
                    }
                }
            }
            WriteBig(out, 0, 4, out.size());
            return out;
        }

        // Moves the file offsets in an 'iloc' box (a copy, patched in place) that point behind the 'meta' box
        // by 'delta', and refuses data that overlaps the box.
        void ShiftItemLocations(std::vector<uint8_t>& iloc, size_t contentOffset, size_t metaStart, size_t metaEnd,
                                int64_t delta)
        {
            const std::span<const uint8_t> data(iloc);
            size_t position = contentOffset;
            const auto version = static_cast<uint8_t>(ReadBig(data, position, 1));
            position += 4;
            if (version > 2)
            {
                Refuse("unknown iloc version");
            }
            const auto sizes = static_cast<uint16_t>(ReadBig(data, position, 2));
            position += 2;
            const size_t offsetSize = (sizes >> 12) & 0xF;
            const size_t lengthSize = (sizes >> 8) & 0xF;
            const size_t baseOffsetSize = (sizes >> 4) & 0xF;
            const size_t indexSize = version >= 1 ? (sizes & 0xF) : 0;
            for (const size_t size : {offsetSize, lengthSize, baseOffsetSize, indexSize})
            {
                if (size != 0 && size != 4 && size != 8)
                {
                    Refuse("invalid iloc field size");
                }
            }
            const uint64_t itemCount = ReadBig(data, position, version < 2 ? 2 : 4);
            position += version < 2 ? 2 : 4;
            auto shift = [&](size_t at, size_t bytes, uint64_t value) {
                const int64_t moved = static_cast<int64_t>(value) + delta;
                const uint64_t limit = bytes == 8 ? UINT64_MAX : 0xFFFFFFFFull;
                if (bytes == 0 || moved < 0 || static_cast<uint64_t>(moved) > limit)
                {
                    Refuse("item location cannot be moved");
                }
                WriteBig(iloc, at, bytes, static_cast<uint64_t>(moved));
            };
            for (uint64_t i = 0; i < itemCount; ++i)
            {
                position += version < 2 ? 2 : 4; // item_ID
                uint16_t method = 0;
                if (version >= 1)
                {
                    method = static_cast<uint16_t>(ReadBig(data, position, 2) & 0xF);
                    position += 2;
                }
                const uint64_t dataReference = ReadBig(data, position, 2);
                position += 2;
                const size_t baseAt = position;
                const uint64_t base = ReadBig(data, position, baseOffsetSize);
                position += baseOffsetSize;
                const uint64_t extents = ReadBig(data, position, 2);
                position += 2;
                const bool inThisFile = method == 0 && dataReference == 0;
                // A base offset behind 'meta' moves all extents at once.
                const bool moveBase = inThisFile && baseOffsetSize != 0 && base >= metaEnd;
                if (moveBase)
                {
                    shift(baseAt, baseOffsetSize, base);
                }
                for (uint64_t e = 0; e < extents; ++e)
                {
                    position += indexSize;
                    const size_t offsetAt = position;
                    const uint64_t offset = ReadBig(data, position, offsetSize);
                    position += offsetSize;
                    const uint64_t length = ReadBig(data, position, lengthSize);
                    position += lengthSize;
                    if (!inThisFile || moveBase)
                    {
                        continue;
                    }
                    if (offset > UINT64_MAX - base)
                    {
                        Refuse("invalid item location");
                    }
                    const uint64_t start = base + offset;
                    if (start >= metaEnd)
                    {
                        shift(offsetAt, offsetSize, offset);
                        continue;
                    }
                    // Data in front of 'meta' stays where it is; data inside it, or running into it, or to
                    // the end of the file (length 0), would move or be cut.
                    const uint64_t end = length == 0 || length > UINT64_MAX - start ? UINT64_MAX : start + length;
                    if (end > metaStart)
                    {
                        Refuse("item data overlaps the meta box");
                    }
                }
            }
        }

        std::vector<uint8_t> PropertyBox(const char (&type)[5], uint8_t value)
        {
            std::vector<uint8_t> box;
            AppendBig(box, 4, 9);
            AppendBig(box, 4, FourCc(type));
            box.push_back(value);
            return box;
        }

        std::vector<uint8_t> Rotate(std::span<const uint8_t> file, int quarterTurnsClockwise)
        {
            // --- the top-level boxes
            const std::vector<Box> top = Children(file, 0, file.size());
            if (top.empty() || top.front().type != FourCc("ftyp"))
            {
                Refuse("not a HEIF file");
            }
            if (Find(top, FourCc("moov")) != nullptr)
            {
                Refuse("image sequences are not supported");
            }
            const Box* meta = Find(top, FourCc("meta"));
            if (meta == nullptr || meta->large)
            {
                Refuse("no usable meta box");
            }
            const std::vector<Box> metaChildren = Children(file, meta->Content() + 4, meta->end);

            // --- primary item and the items that follow its orientation
            const Box* pitm = Find(metaChildren, FourCc("pitm"));
            const Box* iprp = Find(metaChildren, FourCc("iprp"));
            const Box* iloc = Find(metaChildren, FourCc("iloc"));
            if (pitm == nullptr || iprp == nullptr || iloc == nullptr || iprp->large)
            {
                Refuse("missing pitm, iprp or iloc");
            }
            const auto pitmVersion = ReadBig(file, pitm->Content(), 1);
            const auto primary = static_cast<uint32_t>(ReadBig(file, pitm->Content() + 4, pitmVersion == 0 ? 2 : 4));

            std::set<uint32_t> targets{primary};
            if (const Box* iref = Find(metaChildren, FourCc("iref")))
            {
                const size_t idBytes = ReadBig(file, iref->Content(), 1) == 0 ? 2 : 4;
                std::vector<std::pair<uint32_t, uint32_t>> follows; // from -> to, for thmb and auxl
                for (const Box& reference : Children(file, iref->Content() + 4, iref->end))
                {
                    size_t position = reference.Content();
                    const auto from = static_cast<uint32_t>(ReadBig(file, position, idBytes));
                    position += idBytes;
                    const auto count = ReadBig(file, position, 2);
                    position += 2;
                    for (uint64_t i = 0; i < count; ++i)
                    {
                        const auto to = static_cast<uint32_t>(ReadBig(file, position, idBytes));
                        position += idBytes;
                        if (reference.type == FourCc("thmb") || reference.type == FourCc("auxl"))
                        {
                            follows.emplace_back(from, to);
                        }
                    }
                }
                // Thumbnails of the primary picture, auxiliary pictures of either, and so on.
                for (bool added = true; added;)
                {
                    added = false;
                    for (const auto& [from, to] : follows)
                    {
                        if (targets.contains(to) && targets.insert(from).second)
                        {
                            added = true;
                        }
                    }
                }
            }

            // --- properties
            const std::vector<Box> iprpChildren = Children(file, iprp->Content(), iprp->end);
            const Box* ipco = Find(iprpChildren, FourCc("ipco"));
            const Box* ipmaBox = Find(iprpChildren, FourCc("ipma"));
            if (ipco == nullptr || ipmaBox == nullptr || ipco->large || ipmaBox->large)
            {
                Refuse("missing ipco or ipma");
            }
            const std::vector<Box> properties = Children(file, ipco->Content(), ipco->end);
            auto propertyType = [&](uint16_t index) -> uint32_t {
                return index >= 1 && index <= properties.size() ? properties[index - 1].type : 0;
            };
            auto propertyValue = [&](uint16_t index) -> uint8_t {
                const Box& box = properties[index - 1];
                if (box.end - box.Content() < 1)
                {
                    Refuse("invalid transformation property");
                }
                return file[box.Content()];
            };
            Ipma ipma = ParseIpma(file, *ipmaBox);

            std::vector<uint8_t> appended; // new property boxes for ipco
            if (properties.size() >= 0x7FFF)
            {
                Refuse("too many properties");
            }
            uint16_t nextIndex = static_cast<uint16_t>(properties.size() + 1);
            std::map<std::pair<uint32_t, uint8_t>, uint16_t> created;
            auto findOrAdd = [&](const char (&type)[5], uint8_t value) -> uint16_t {
                for (size_t i = 1; i <= properties.size(); ++i)
                {
                    const Box& box = properties[i - 1];
                    if (box.type == FourCc(type) && box.end - box.Content() == 1 && file[box.Content()] == value)
                    {
                        return static_cast<uint16_t>(i);
                    }
                }
                const auto key = std::make_pair(FourCc(type), value);
                if (const auto it = created.find(key); it != created.end())
                {
                    return it->second;
                }
                if (nextIndex >= 0x7FFF)
                {
                    Refuse("too many properties");
                }
                const auto box = PropertyBox(type, value);
                appended.insert(appended.end(), box.begin(), box.end());
                created[key] = nextIndex;
                return nextIndex++;
            };

            // Anticlockwise quarter turns, as irot counts them.
            const int turns = ((-quarterTurnsClockwise) % 4 + 4) % 4;
            size_t rotated = 0;
            for (auto& [item, list] : ipma.entries)
            {
                if (!targets.contains(item))
                {
                    continue;
                }
                Transform transform;
                bool transformed = false;
                std::vector<Association> kept;
                for (const Association& association : list)
                {
                    const uint32_t type = propertyType(association.index);
                    if (type == FourCc("irot"))
                    {
                        transform.Rotate(propertyValue(association.index) & 3);
                        transformed = true;
                    }
                    else if (type == FourCc("imir"))
                    {
                        transform.Mirror((propertyValue(association.index) & 1) != 0);
                        transformed = true;
                    }
                    else
                    {
                        if (transformed && type == FourCc("clap"))
                        {
                            Refuse("cropping after a transformation");
                        }
                        kept.push_back(association);
                    }
                }
                transform.Rotate(turns);
                if (transform.quarter != 0)
                {
                    kept.push_back({true, findOrAdd("irot", static_cast<uint8_t>(transform.quarter))});
                }
                if (transform.mirrored)
                {
                    kept.push_back({true, findOrAdd("imir", 0)});
                }
                list = std::move(kept);
                ++rotated;
            }
            if (rotated == 0)
            {
                Refuse("the primary picture has no properties");
            }

            // --- rebuild ipco, ipma, iprp and meta
            std::vector<uint8_t> newIpco(file.begin() + ipco->start, file.begin() + ipco->end);
            newIpco.insert(newIpco.end(), appended.begin(), appended.end());
            WriteBig(newIpco, 0, 4, newIpco.size());
            const std::vector<uint8_t> newIpma = WriteIpma(ipma);

            std::vector<uint8_t> newIprp(file.begin() + iprp->start, file.begin() + iprp->Content());
            for (const Box& child : iprpChildren)
            {
                if (&child == ipco)
                {
                    newIprp.insert(newIprp.end(), newIpco.begin(), newIpco.end());
                }
                else if (&child == ipmaBox)
                {
                    newIprp.insert(newIprp.end(), newIpma.begin(), newIpma.end());
                }
                else
                {
                    newIprp.insert(newIprp.end(), file.begin() + child.start, file.begin() + child.end);
                }
            }
            WriteBig(newIprp, 0, 4, newIprp.size());

            const int64_t delta = static_cast<int64_t>(newIprp.size()) - static_cast<int64_t>(iprp->end - iprp->start);
            std::vector<uint8_t> newMeta(file.begin() + meta->start, file.begin() + meta->Content() + 4);
            for (const Box& child : metaChildren)
            {
                if (&child == iprp)
                {
                    newMeta.insert(newMeta.end(), newIprp.begin(), newIprp.end());
                }
                else if (&child == iloc)
                {
                    std::vector<uint8_t> patched(file.begin() + child.start, file.begin() + child.end);
                    ShiftItemLocations(patched, child.header, meta->start, meta->end, delta);
                    newMeta.insert(newMeta.end(), patched.begin(), patched.end());
                }
                else
                {
                    newMeta.insert(newMeta.end(), file.begin() + child.start, file.begin() + child.end);
                }
            }
            if (newMeta.size() > 0xFFFFFFFFull)
            {
                Refuse("meta box too large");
            }
            WriteBig(newMeta, 0, 4, newMeta.size());

            std::vector<uint8_t> result(file.begin(), file.begin() + meta->start);
            result.insert(result.end(), newMeta.begin(), newMeta.end());
            result.insert(result.end(), file.begin() + meta->end, file.end());
            return result;
        }
    }

    RotationResult RotateLossless(std::span<const uint8_t> file, int quarterTurnsClockwise)
    {
        try
        {
            return {Rotate(file, quarterTurnsClockwise), {}};
        }
        catch (const Refused& refused)
        {
            return {{}, refused.reason};
        }
        catch (const std::bad_alloc&)
        {
            return {{}, "out of memory"};
        }
    }
}
