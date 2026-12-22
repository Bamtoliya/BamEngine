#include "OscPacket.h"

#include <cstring>

namespace Engine::Avatar
{
	namespace
	{
		constexpr std::size_t kMaxOscBundleDepth = 4u;

		std::size_t Align4(std::size_t n)
		{
			return (n + 3u) & ~std::size_t(3u);
		}

		uint32 ReadU32BE(const uint8* p)
		{
			return (static_cast<uint32>(p[0]) << 24) |
				(static_cast<uint32>(p[1]) << 16) |
				(static_cast<uint32>(p[2]) << 8) |
				static_cast<uint32>(p[3]);
		}

		uint64 ReadU64BE(const uint8* p)
		{
			return (static_cast<uint64>(ReadU32BE(p)) << 32) | static_cast<uint64>(ReadU32BE(p + 4));
		}

		void WriteU32BE(std::vector<uint8>& out, uint32 v)
		{
			out.push_back(static_cast<uint8>((v >> 24) & 0xFFu));
			out.push_back(static_cast<uint8>((v >> 16) & 0xFFu));
			out.push_back(static_cast<uint8>((v >> 8) & 0xFFu));
			out.push_back(static_cast<uint8>(v & 0xFFu));
		}

		void WriteU64BE(std::vector<uint8>& out, uint64 v)
		{
			WriteU32BE(out, static_cast<uint32>((v >> 32) & 0xFFFFFFFFu));
			WriteU32BE(out, static_cast<uint32>(v & 0xFFFFFFFFu));
		}

		void WritePaddedString(std::vector<uint8>& out, std::string_view s)
		{
			out.insert(out.end(), s.begin(), s.end());
			out.push_back(0u);
			while ((out.size() & 3u) != 0u)
				out.push_back(0u);
		}

		bool ReadPaddedString(std::span<const uint8> buf, std::size_t& offset, std::string& out)
		{
			if (offset >= buf.size()) return false;
			std::size_t nulPos = offset;
			while (nulPos < buf.size() && buf[nulPos] != 0u)
				++nulPos;
			if (nulPos >= buf.size()) return false;
			out.assign(reinterpret_cast<const char*>(buf.data() + offset), nulPos - offset);
			const std::size_t next = Align4(nulPos + 1u);
			if (next > buf.size()) return false;
			offset = next;
			return true;
		}

		bool DecodeMessageImpl(std::span<const uint8> buf, OscMessage& out)
		{
			std::size_t offset = 0u;
			if (!ReadPaddedString(buf, offset, out.address)) return false;
			if (out.address.empty() || out.address[0] != '/') return false;

			std::string typeTags;
			if (!ReadPaddedString(buf, offset, typeTags)) return false;
			if (typeTags.empty() || typeTags[0] != ',') return false;

			out.args.clear();
			out.args.reserve(typeTags.size() - 1u);
			for (std::size_t i = 1u; i < typeTags.size(); ++i)
			{
				const char tag = typeTags[i];
				if (tag == 'i')
				{
					if (offset + 4u > buf.size()) return false;
					const int32 val = static_cast<int32>(ReadU32BE(buf.data() + offset));
					offset += 4u;
					out.args.emplace_back(val);
				}
				else if (tag == 'f')
				{
					if (offset + 4u > buf.size()) return false;
					const uint32 bits = ReadU32BE(buf.data() + offset);
					offset += 4u;
					f32 val = 0.0f;
					std::memcpy(&val, &bits, sizeof(f32));
					out.args.emplace_back(val);
				}
				else if (tag == 's')
				{
					std::string str;
					if (!ReadPaddedString(buf, offset, str)) return false;
					out.args.emplace_back(std::move(str));
				}
				else if (tag == 'T')
				{
					out.args.emplace_back(true);
				}
				else if (tag == 'F')
				{
					out.args.emplace_back(false);
				}
				else
				{
					return false;
				}
			}
			return true;
		}

		bool DecodeRecursive(std::span<const uint8> buf, std::vector<OscMessage>& outMessages, uint64* outBundleTimetag, std::size_t depth)
		{
			if (depth > kMaxOscBundleDepth || buf.size() < 4u) return false;

			// OSC Bundle: "#bundle\0" (8 bytes) + uint64 timetag (8 bytes) + [uint32 size + payload]...
			if (buf.size() >= 16u && std::memcmp(buf.data(), "#bundle\0", 8u) == 0)
			{
				const uint64 timetag = ReadU64BE(buf.data() + 8u);
				if (outBundleTimetag && depth == 0u)
					*outBundleTimetag = timetag;

				std::size_t offset = 16u;
				while (offset < buf.size())
				{
					if (offset + 4u > buf.size()) return false;
					const uint32 elemSize = ReadU32BE(buf.data() + offset);
					offset += 4u;
					if (elemSize == 0u || offset + elemSize > buf.size()) return false;
					if (!DecodeRecursive(buf.subspan(offset, elemSize), outMessages, nullptr, depth + 1u))
						return false;
					offset += elemSize;
				}
				return true;
			}

			OscMessage msg{};
			if (!DecodeMessageImpl(buf, msg)) return false;
			outMessages.push_back(std::move(msg));
			return true;
		}
	}

	bool OscMessage::TryGetString(std::size_t idx, std::string& out) const
	{
		if (idx >= args.size()) return false;
		if (const auto* s = std::get_if<std::string>(&args[idx]))
		{
			out = *s;
			return true;
		}
		return false;
	}

	bool OscMessage::TryGetFloat(std::size_t idx, f32& out) const
	{
		if (idx >= args.size()) return false;
		if (const auto* f = std::get_if<f32>(&args[idx]))
		{
			out = *f;
			return true;
		}
		if (const auto* i = std::get_if<int32>(&args[idx]))
		{
			out = static_cast<f32>(*i);
			return true;
		}
		return false;
	}

	bool OscMessage::TryGetInt(std::size_t idx, int32& out) const
	{
		if (idx >= args.size()) return false;
		if (const auto* i = std::get_if<int32>(&args[idx]))
		{
			out = *i;
			return true;
		}
		return false;
	}

	bool OscPacket::Decode(std::span<const uint8> datagram, std::vector<OscMessage>& outMessages, uint64* outBundleTimetag)
	{
		outMessages.clear();
		if (outBundleTimetag) *outBundleTimetag = 0u;
		return DecodeRecursive(datagram, outMessages, outBundleTimetag, 0u);
	}

	void OscPacket::EncodeMessage(const OscMessage& message, std::vector<uint8>& outBytes)
	{
		outBytes.clear();
		WritePaddedString(outBytes, message.address);

		std::string tags = ",";
		tags.reserve(1u + message.args.size());
		for (const auto& arg : message.args)
		{
			if (std::holds_alternative<int32>(arg)) tags.push_back('i');
			else if (std::holds_alternative<f32>(arg)) tags.push_back('f');
			else if (std::holds_alternative<std::string>(arg)) tags.push_back('s');
			else if (const auto* b = std::get_if<bool>(&arg)) tags.push_back(*b ? 'T' : 'F');
		}
		WritePaddedString(outBytes, tags);

		for (const auto& arg : message.args)
		{
			if (const auto* i = std::get_if<int32>(&arg))
			{
				WriteU32BE(outBytes, static_cast<uint32>(*i));
			}
			else if (const auto* f = std::get_if<f32>(&arg))
			{
				uint32 bits = 0u;
				std::memcpy(&bits, f, sizeof(f32));
				WriteU32BE(outBytes, bits);
			}
			else if (const auto* s = std::get_if<std::string>(&arg))
			{
				WritePaddedString(outBytes, *s);
			}
		}
	}

	void OscPacket::EncodeBundle(const std::vector<OscMessage>& messages, uint64 timetag, std::vector<uint8>& outBytes)
	{
		outBytes.clear();
		const char header[8] = { '#', 'b', 'u', 'n', 'd', 'l', 'e', '\0' };
		outBytes.insert(outBytes.end(), header, header + 8u);
		WriteU64BE(outBytes, timetag);

		std::vector<uint8> msgBuf;
		for (const auto& msg : messages)
		{
			EncodeMessage(msg, msgBuf);
			WriteU32BE(outBytes, static_cast<uint32>(msgBuf.size()));
			outBytes.insert(outBytes.end(), msgBuf.begin(), msgBuf.end());
		}
	}
}
