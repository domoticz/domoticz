#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace OpenWebNetEnergy
{
// Prefer a valid legacy reading, including one arriving after a probe timeout.
// Once legacy is confirmed, a failed poll must not switch it back to 72#1.
class Source
{
public:
	/// @brief Return whether neither totalizer source has been selected.
	bool IsUnknown() const { return m_source == 0; }
	/// @brief Return whether dimension 72#1 is selected, even before its first reading.
	bool UsesFallback() const { return m_source == 2; }
	/// @brief Return whether a published fallback total needs alignment with legacy readings.
	bool NeedsLegacyAlignment() const { return UsesFallback() && m_fallbackAccepted; }
	/// @brief Record a validated dimension-72#1 total accepted for publication.
	void AcceptFallbackReading() { m_fallbackAccepted = true; }
	/// @brief Prefer a valid dimension-51 reading, including after fallback selection.
	bool AcceptLegacy()
	{
		m_source = 1;
		m_fallbackAccepted = false;
		return true;
	}
	/// @brief Enable dimension 72#1 only while the legacy source is unconfirmed.
	void EnableFallback()
	{
		if (IsUnknown())
			m_source = 2;
	}
private:
	int m_source = 0;
	bool m_fallbackAccepted = false;
};

/**
 * @brief Parse an unsigned decimal counter without accepting signs or overflow.
 * @param text Nonempty sequence of decimal digits.
 * @param value Receives the parsed value; may be modified on failure.
 * @return True if the entire input fits in uint64_t.
 */
inline bool ParseUnsigned(const std::string &text, uint64_t &value)
{
	if (text.empty())
		return false;
	value = 0;
	for (const char ch : text)
	{
		if (ch < '0' || ch > '9' || value > (std::numeric_limits<uint64_t>::max() - (ch - '0')) / 10)
			return false;
		value = value * 10 + (ch - '0');
	}
	return true;
}

struct Totalizer
{
	uint64_t raw = 0;
	uint64_t total = 0;
	uint64_t reset = 0;
	uint64_t unknownDelta = 0; // Provisional consumption since the last known reset epoch.
};

/**
 * @brief Restore a saved baseline, accepting the original three-field format.
 * @return False for malformed fields or inconsistent provisional consumption.
 */
inline bool ReadTotalizerState(const std::vector<std::string> &fields, Totalizer &state)
{
	Totalizer parsed;
	if ((fields.size() != 3 && fields.size() != 4)
		|| !ParseUnsigned(fields[0], parsed.raw) || !ParseUnsigned(fields[1], parsed.total)
		|| !ParseUnsigned(fields[2], parsed.reset)
		|| (fields.size() == 4 && !ParseUnsigned(fields[3], parsed.unknownDelta))
		|| parsed.unknownDelta > parsed.raw || parsed.unknownDelta > parsed.total
		|| (parsed.reset == 0 && parsed.unknownDelta != 0))
		return false;
	state = parsed;
	return true;
}

/// @brief Save provisional consumption only while a known epoch remains unresolved.
inline std::string WriteTotalizerState(const Totalizer &state)
{
	std::string result = std::to_string(state.raw) + "|" + std::to_string(state.total) + "|" + std::to_string(state.reset);
	if (state.unknownDelta != 0)
		result += "|" + std::to_string(state.unknownDelta);
	return result;
}

/**
 * @brief Validate and decode a WHO 18 dimension-72#1 reading.
 * @param values Energy in Wh followed by reset day, month, year, hour and minute.
 * @param sample Receives the raw total and minute-resolution reset key on success.
 * @return False for malformed fields, overflow or an invalid day within a month.
 * An entirely zero reset timestamp denotes unknown metadata. Other dates require
 * nonzero day and month. Failure leaves sample unchanged.
 */
inline bool ReadTotalizer(const std::vector<std::string> &values, Totalizer &sample)
{
	if (values.size() != 6)
		return false;
	uint64_t fields[6];
	for (size_t i = 0; i < 6; ++i)
		if (!ParseUnsigned(values[i], fields[i]))
			return false;
	if (fields[1] == 0 && fields[2] == 0 && fields[3] == 0 && fields[4] == 0 && fields[5] == 0)
	{
		sample.raw = sample.total = fields[0];
		sample.reset = 0;
		sample.unknownDelta = 0;
		return true;
	}
	if (fields[1] == 0 || fields[2] == 0 || fields[2] > 12 || fields[3] > 9999 || fields[4] > 23 || fields[5] > 59)
		return false;
	const uint64_t year = fields[3];
	const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	static const uint64_t monthDays[13] = { 31, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	const uint64_t maxDay = (fields[2] == 2 && leap) ? 29 : monthDays[fields[2]];
	if (fields[1] > maxDay)
		return false;
	sample.raw = sample.total = fields[0];
	sample.reset = ((((fields[3] * 13 + fields[2]) * 32 + fields[1]) * 24 + fields[4]) * 60 + fields[5]);
	sample.unknownDelta = 0;
	return true;
}

/**
 * @brief Accumulate consumption across changes in the reported reset timestamp.
 * @param previous Last accepted raw counter, logical total and reset key.
 * @param sample New reading; its logical total is updated only on success.
 * @return False for older known reset keys, unconfirmed counter regressions or overflow.
 * When either reset timestamp is unknown, count only nonnegative raw deltas and
 * retain the last known reset key. Learning a timestamp does not itself imply a reset.
 * A newer reset with a lower raw counter keeps prior consumption and adds the
 * full new counter. Without a raw decrease, provisional increments are reconciled
 * as an overlap with the newly identified epoch; that epoch attribution is ambiguous.
 * Duplicate readings add nothing. Resets within one minute cannot be distinguished
 * reliably from delayed readings because the protocol provides no finer reset key.
 */
inline bool AdvanceTotalizer(const Totalizer &previous, Totalizer &sample)
{
	// Ignore delayed packets from before a reset, and regressing readings
	// with an unchanged reset date. Neither should create consumption.
	const bool knownResets = previous.reset != 0 && sample.reset != 0;
	if ((knownResets && sample.reset < previous.reset)
		|| ((!knownResets || sample.reset == previous.reset) && sample.raw < previous.raw))
		return false;
	const bool newReset = knownResets && sample.reset > previous.reset;
	uint64_t delta;
	if (newReset)
	{
		delta = sample.raw;
		// A raw decrease confirms a reset after the last accepted reading.
		// Preserve the consumption already counted before that decrease.
		if (sample.raw >= previous.raw)
		{
			if (delta < previous.unknownDelta)
				return false;
			delta -= previous.unknownDelta;
		}
	}
	else
		delta = sample.raw - previous.raw;
	if (previous.total > std::numeric_limits<uint64_t>::max() - delta)
		return false;
	sample.total = previous.total + delta;
	sample.unknownDelta = 0;
	if (sample.reset == 0)
	{
		if (previous.reset != 0)
			sample.unknownDelta = previous.unknownDelta + delta;
		sample.reset = previous.reset;
	}
	return true;
}
}
