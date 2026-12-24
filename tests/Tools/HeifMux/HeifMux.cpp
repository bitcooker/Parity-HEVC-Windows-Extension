// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 bitcooker

// HeifMux: wraps raw HEVC streams (Annex B, one picture each, as written by `ffmpeg -f hevc`) into a
// HEIF file, for generating test pictures. Supports colour information (nclx), an alpha plane as an
// auxiliary picture, and several top-level pictures.
//
// Usage: HeifMux --out <file.heic> --image <a.hevc> [--nclx P,T,M,F] [--alpha <alpha.hevc>]
//                [--image <b.hevc> ...]
//   The first --image is the primary picture; --nclx and --alpha apply to the preceding --image.
//   nclx: colour primaries, transfer characteristics, matrix coefficients, full range (0 or 1).

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using Bytes = std::vector<uint8_t>;

    struct Nclx
    {
        uint16_t primaries, transfer, matrix;
        bool fullRange;
    };

    struct Stream
    {
        Bytes hvcC;    // configuration record
        Bytes data;    // VCL NAL units with 4-byte length prefixes
        uint32_t width = 0;
        uint32_t height = 0;
        uint8_t chromaFormat = 0;
        uint8_t bitDepth = 8;
    };

    struct Picture
    {
        Stream colour;
        std::optional<Nclx> nclx;
        std::optional<Stream> alpha;
    };

    void Put16(Bytes& out, uint32_t v)
    {
        out.push_back(uint8_t(v >> 8));
        out.push_back(uint8_t(v));
    }

    void Put32(Bytes& out, uint32_t v)
    {
        Put16(out, v >> 16);
        Put16(out, v & 0xFFFF);
    }

    void PutType(Bytes& out, const char* type)
    {
        out.insert(out.end(), type, type + 4);
    }

    void Append(Bytes& out, const Bytes& more)
    {
        out.insert(out.end(), more.begin(), more.end());
    }

    Bytes Box(const char* type, const Bytes& payload)
    {
        Bytes out;
        Put32(out, uint32_t(payload.size() + 8));
        PutType(out, type);
        Append(out, payload);
        return out;
    }

    Bytes FullBox(const char* type, uint8_t version, uint32_t flags, const Bytes& payload)
    {
        Bytes body{version, uint8_t(flags >> 16), uint8_t(flags >> 8), uint8_t(flags)};
        Append(body, payload);
        return Box(type, body);
    }

    Bytes ReadFile(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("cannot read " + path);
        }
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    // Splits an Annex B byte stream into NAL units (without start codes).
    std::vector<Bytes> SplitNalUnits(const Bytes& stream)
    {
        std::vector<Bytes> units;
        size_t start = std::string::npos;
        for (size_t i = 0; i + 3 <= stream.size(); ++i)
        {
            if (stream[i] == 0 && stream[i + 1] == 0 && stream[i + 2] == 1)
            {
                if (start != std::string::npos)
                {
                    size_t end = i;
                    while (end > start && stream[end - 1] == 0)
                    {
                        --end;
                    }
                    units.emplace_back(stream.begin() + start, stream.begin() + end);
                }
                start = i + 3;
                i += 2;
            }
        }
        if (start != std::string::npos && start < stream.size())
        {
            units.emplace_back(stream.begin() + start, stream.end());
        }
        return units;
    }

    // NAL payload without emulation prevention bytes, after the 2-byte NAL header.
    Bytes Rbsp(const Bytes& nal)
    {
        Bytes out;
        for (size_t i = 2; i < nal.size(); ++i)
        {
            if (i + 2 < nal.size() && nal[i] == 0 && nal[i + 1] == 0 && nal[i + 2] == 3)
            {
                out.push_back(0);
                out.push_back(0);
                i += 2;
                continue;
            }
            out.push_back(nal[i]);
        }
        return out;
    }

    class BitReader
    {
    public:
        explicit BitReader(const Bytes& data) : data_(data)
        {
        }

        uint32_t Bits(int count)
        {
            uint32_t value = 0;
            for (int i = 0; i < count; ++i)
            {
                if (position_ / 8 >= data_.size())
                {
                    throw std::runtime_error("SPS too short");
                }
                value = (value << 1) | ((data_[position_ / 8] >> (7 - position_ % 8)) & 1);
                ++position_;
            }
            return value;
        }

        uint32_t Ue()
        {
            int zeros = 0;
            while (Bits(1) == 0)
            {
                ++zeros;
            }
            return (1u << zeros) - 1 + Bits(zeros);
        }

    private:
        const Bytes& data_;
        size_t position_ = 0;
    };

    Stream ReadStream(const std::string& path)
    {
        std::vector<Bytes> parameterSets[3]; // VPS, SPS, PPS
        Stream stream;
        for (const auto& nal : SplitNalUnits(ReadFile(path)))
        {
            const int type = (nal[0] >> 1) & 0x3F;
            if (type >= 32 && type <= 34)
            {
                parameterSets[type - 32].push_back(nal);
            }
            else if (type < 32)
            {
                Put32(stream.data, uint32_t(nal.size()));
                Append(stream.data, nal);
            }
        }
        if (parameterSets[1].empty() || stream.data.empty())
        {
            throw std::runtime_error(path + ": no SPS or no picture data");
        }

        const Bytes sps = Rbsp(parameterSets[1][0]);
        BitReader bits(sps);
        bits.Bits(4);
        if (bits.Bits(3) != 0)
        {
            throw std::runtime_error(path + ": sub-layers are not supported");
        }
        bits.Bits(1);
        bits.Bits(96); // profile_tier_level for one layer: sps bytes 1 to 12
        bits.Ue();
        stream.chromaFormat = uint8_t(bits.Ue());
        if (stream.chromaFormat == 3)
        {
            bits.Bits(1);
        }
        uint32_t width = bits.Ue();
        uint32_t height = bits.Ue();
        if (bits.Bits(1))
        {
            const uint32_t subWidth = stream.chromaFormat == 1 || stream.chromaFormat == 2 ? 2 : 1;
            const uint32_t subHeight = stream.chromaFormat == 1 ? 2 : 1;
            const uint32_t left = bits.Ue(), right = bits.Ue(), top = bits.Ue(), bottom = bits.Ue();
            width -= subWidth * (left + right);
            height -= subHeight * (top + bottom);
        }
        stream.width = width;
        stream.height = height;
        stream.bitDepth = uint8_t(bits.Ue() + 8);
        const uint8_t chromaDepth = uint8_t(bits.Ue() + 8);

        Bytes& c = stream.hvcC;
        c.push_back(1);
        c.insert(c.end(), sps.begin() + 1, sps.begin() + 13); // profile, compatibility, constraints, level
        Put16(c, 0xF000);
        c.push_back(0xFC);
        c.push_back(uint8_t(0xFC | stream.chromaFormat));
        c.push_back(uint8_t(0xF8 | (stream.bitDepth - 8)));
        c.push_back(uint8_t(0xF8 | (chromaDepth - 8)));
        Put16(c, 0);
        c.push_back(0x0F); // one temporal layer, nested, 4-byte NAL lengths
        uint8_t arrays = 0;
        for (const auto& sets : parameterSets)
        {
            arrays += sets.empty() ? 0 : 1;
        }
        c.push_back(arrays);
        for (int index = 0; index < 3; ++index)
        {
            if (parameterSets[index].empty())
            {
                continue;
            }
            c.push_back(uint8_t(0x80 | (32 + index)));
            Put16(c, uint32_t(parameterSets[index].size()));
            for (const auto& nal : parameterSets[index])
            {
                Put16(c, uint32_t(nal.size()));
                Append(c, nal);
            }
        }
        return stream;
    }

    struct Item
    {
        uint16_t id;
        const Stream* stream;
        bool hidden;
        std::vector<uint8_t> properties; // 1-based ipco indexes; the top bit marks essential ones
    };

    void Write(const std::string& path, const std::vector<Picture>& pictures)
    {
        Bytes ipco;
        uint8_t propertyCount = 0;
        const auto addProperty = [&](const Bytes& box) {
            Append(ipco, box);
            return ++propertyCount;
        };
        const auto pixi = [](const Stream& s) {
            const uint8_t channels = s.chromaFormat == 0 ? 1 : 3;
            Bytes payload{channels};
            payload.insert(payload.end(), channels, s.bitDepth);
            return FullBox("pixi", 0, 0, payload);
        };
        const auto ispe = [](const Stream& s) {
            Bytes payload;
            Put32(payload, s.width);
            Put32(payload, s.height);
            return FullBox("ispe", 0, 0, payload);
        };

        std::vector<Item> items;
        Bytes iref;
        uint16_t nextId = 1;
        for (const auto& picture : pictures)
        {
            Item colour{nextId++, &picture.colour, false, {}};
            colour.properties.push_back(uint8_t(0x80 | addProperty(Box("hvcC", picture.colour.hvcC))));
            colour.properties.push_back(addProperty(ispe(picture.colour)));
            colour.properties.push_back(addProperty(pixi(picture.colour)));
            if (picture.nclx)
            {
                Bytes payload;
                PutType(payload, "nclx");
                Put16(payload, picture.nclx->primaries);
                Put16(payload, picture.nclx->transfer);
                Put16(payload, picture.nclx->matrix);
                payload.push_back(picture.nclx->fullRange ? 0x80 : 0);
                colour.properties.push_back(addProperty(Box("colr", payload)));
            }
            items.push_back(colour);
            if (picture.alpha)
            {
                Item alpha{nextId++, &*picture.alpha, true, {}};
                alpha.properties.push_back(uint8_t(0x80 | addProperty(Box("hvcC", picture.alpha->hvcC))));
                alpha.properties.push_back(addProperty(ispe(*picture.alpha)));
                alpha.properties.push_back(addProperty(pixi(*picture.alpha)));
                const std::string urn = "urn:mpeg:hevc:2015:auxid:1";
                Bytes auxType(urn.begin(), urn.end());
                auxType.push_back(0);
                alpha.properties.push_back(uint8_t(0x80 | addProperty(FullBox("auxC", 0, 0, auxType))));
                Bytes reference;
                Put16(reference, alpha.id);
                Put16(reference, 1);
                Put16(reference, colour.id);
                Append(iref, Box("auxl", reference));
                items.push_back(alpha);
            }
        }

        Bytes hdlr;
        Put32(hdlr, 0);
        PutType(hdlr, "pict");
        hdlr.insert(hdlr.end(), 13, 0); // reserved and an empty name
        Bytes pitm;
        Put16(pitm, items[0].id);
        Bytes iinf;
        Put16(iinf, uint32_t(items.size()));
        Bytes ipma;
        Put32(ipma, uint32_t(items.size()));
        for (const auto& item : items)
        {
            Bytes infe;
            Put16(infe, item.id);
            Put16(infe, 0);
            PutType(infe, "hvc1");
            infe.push_back(0);
            Append(iinf, FullBox("infe", 2, item.hidden ? 1 : 0, infe));
            Put16(ipma, item.id);
            ipma.push_back(uint8_t(item.properties.size()));
            Append(ipma, item.properties);
        }
        Bytes iprp = Box("ipco", ipco);
        Append(iprp, FullBox("ipma", 0, 0, ipma));

        Bytes ftypPayload;
        PutType(ftypPayload, "heic");
        Put32(ftypPayload, 0);
        for (const char* brand : {"mif1", "heic", "miaf"})
        {
            PutType(ftypPayload, brand);
        }
        const Bytes ftyp = Box("ftyp", ftypPayload);

        // iloc has fixed-size fields, so the meta box size is known before the offsets are.
        const auto buildMeta = [&](uint32_t mdatStart) {
            Bytes iloc{0x44, 0x00};
            Put16(iloc, uint32_t(items.size()));
            uint32_t offset = mdatStart;
            for (const auto& item : items)
            {
                Put16(iloc, item.id);
                Put16(iloc, 0);
                Put16(iloc, 1);
                Put32(iloc, offset);
                Put32(iloc, uint32_t(item.stream->data.size()));
                offset += uint32_t(item.stream->data.size());
            }
            Bytes meta = FullBox("hdlr", 0, 0, hdlr);
            Append(meta, FullBox("pitm", 0, 0, pitm));
            Append(meta, FullBox("iinf", 0, 0, iinf));
            if (!iref.empty())
            {
                Append(meta, FullBox("iref", 0, 0, iref));
            }
            Append(meta, Box("iprp", iprp));
            Append(meta, FullBox("iloc", 0, 0, iloc));
            return FullBox("meta", 0, 0, meta);
        };
        const uint32_t mdatStart = uint32_t(ftyp.size() + buildMeta(0).size() + 8);
        Bytes mdat;
        for (const auto& item : items)
        {
            Append(mdat, item.stream->data);
        }

        std::ofstream out(path, std::ios::binary);
        for (const Bytes& part : {ftyp, buildMeta(mdatStart), Box("mdat", mdat)})
        {
            out.write(reinterpret_cast<const char*>(part.data()), std::streamsize(part.size()));
        }
        if (!out)
        {
            throw std::runtime_error("cannot write " + path);
        }
    }
}

int main(int argc, char** argv)
{
    try
    {
        std::string output;
        std::vector<Picture> pictures;
        for (int i = 1; i + 1 < argc; i += 2)
        {
            const std::string option = argv[i];
            const std::string value = argv[i + 1];
            if (option == "--out")
            {
                output = value;
            }
            else if (option == "--image")
            {
                pictures.push_back({ReadStream(value), std::nullopt, std::nullopt});
            }
            else if (option == "--nclx" && !pictures.empty())
            {
                unsigned p = 0, t = 0, m = 0, f = 0;
                if (sscanf_s(value.c_str(), "%u,%u,%u,%u", &p, &t, &m, &f) != 4)
                {
                    throw std::runtime_error("--nclx expects P,T,M,F");
                }
                pictures.back().nclx = Nclx{uint16_t(p), uint16_t(t), uint16_t(m), f != 0};
            }
            else if (option == "--alpha" && !pictures.empty())
            {
                pictures.back().alpha = ReadStream(value);
            }
            else
            {
                throw std::runtime_error("unknown option " + option);
            }
        }
        if (output.empty() || pictures.empty())
        {
            std::printf("Usage: HeifMux --out <file.heic> --image <a.hevc> [--nclx P,T,M,F] [--alpha <alpha.hevc>] "
                        "[--image <b.hevc> ...]\n");
            return 2;
        }
        Write(output, pictures);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "HeifMux: %s\n", error.what());
        return 1;
    }
}
