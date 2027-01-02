#include "stdafx.h"
#include "CounterHelper.h"

#include "DomoticzHardware.h"
#include "../main/SQLHelper.h"
#include "../main/Logger.h"
#include "../main/Helper.h"
#include <algorithm>

// Minimum drop (in kWh) required to treat a decrease in rTotal as a counter reset.
// This absorbs floating-point rounding from the /1000 divisions in InitInt:
//   m_CounterOffset    = LastLevel (integer Wh) / 1000.0
//   m_nLastCounterValue = sValue counter (float Wh string) / 1000.0
// The two values may differ by up to ~0.001 kWh due to decimal/binary conversion.
// Devices that report kWh with only 1 decimal place add up to 0.05 kWh of apparent
// jitter. A tolerance of 0.1 kWh (100 Wh) absorbs all of these cases while being
// negligible compared to any real counter reset (which goes back towards 0).
constexpr double COUNTER_RESET_TOLERANCE_KWH = 0.1;

// A device that restarts can count from zero for a while and then restore its stored total. Within this
// time, a jump from less than half the old value straight back to it (plus this margin for what was used
// meanwhile) is such a restore. A counter that really started again does not get there in one step.
constexpr time_t COUNTER_RESTORE_WINDOW_SECONDS = 3600;
constexpr double COUNTER_RESTORE_MARGIN_KWH = 1.0;

CounterHelper::CounterHelper()
{
	m_devtype = pTypeGeneral;
	m_subtype = sTypeKwh;
}

CounterHelper::~CounterHelper()
{
}

void CounterHelper::SetType(const int devtype, const int subtype)
{
	m_devtype = devtype;
	m_subtype = subtype;
}

void CounterHelper::Reset()
{
	m_nLastCounterValue = 0;
	m_CounterOffset = 0;
	m_bPendingReset = false;
	m_pendingOffset = 0;
	m_bCanUndoReset = false;
	m_bSawZero = false;
	m_previousValue = 0;
	if (!m_bInitialized)
		return;
	m_sql.safe_query("UPDATE DeviceStatus SET LastLevel=0, LastUpdate='%s' WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type=%d) AND (SubType=%d)",
		TimeToString(nullptr, TF_DateTime).c_str(),
		m_HwdID, m_szID.c_str(), m_Unit,
		m_devtype, m_subtype
		);
}

void CounterHelper::Init(const CDomoticzHardwareBase* pHardwareBase, const int NodeID, const int ChildID, const uint8_t Unit)
{
	if (m_bInitialized)
		return; // Already initialized

	if (pHardwareBase == nullptr)
	{
		_log.Log(LOG_ERROR, "CounterHelper: Init called with null hardware base pointer");
		return;
	}

	m_HwdID = pHardwareBase->m_HwdID;
	m_Unit = Unit;
	m_szID = std_format("%08X", (unsigned int)(NodeID << 8) | ChildID);

	InitInt();
}

void CounterHelper::Init(const CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit)
{
	if (m_bInitialized)
		return; // Already initialized

	if (pHardwareBase == nullptr)
	{
		_log.Log(LOG_ERROR, "CounterHelper: Init called with null hardware base pointer");
		return;
	}

	m_HwdID = pHardwareBase->m_HwdID;
	m_Unit = Unit;
	m_szID = szDeviceID;

	InitInt();
}

void CounterHelper::InitInt()
{
	auto result = m_sql.safe_query("SELECT sValue, LastLevel, ID, Name FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type=%d) AND (SubType=%d)",
		m_HwdID, m_szID.c_str(), m_Unit,
		m_devtype, m_subtype);
	if (!result.empty())
	{
		std::string sValue = result[0][0];
		m_DeviceIdx = std::stoi(result[0][2]);
		m_DeviceName = result[0][3];

		try
		{
			m_CounterOffset = std::stod(result[0][1]) / 1000.0;
		}
		catch (const std::exception& e)
		{
			_log.Log(LOG_ERROR, "CounterHelper: Failed to parse counter offset from DB value '%s': %s", result[0][1].c_str(), e.what());
			m_CounterOffset = 0;
		}

		size_t pos = sValue.find(';');
		if (pos != std::string::npos)
		{
			try
			{
				m_nLastCounterValue = std::stod(sValue.substr(pos + 1)) / 1000.0;
			}
			catch (const std::exception& e)
			{
				_log.Log(LOG_ERROR, "CounterHelper: Failed to parse last counter value from DB value '%s': %s", sValue.c_str(), e.what());
				m_nLastCounterValue = 0;
			}
		}

		// Sanity check: offset should always be less than the combined total
		// (combined total = offset + device reading, so offset < total always).
		//
		// Three distinct failure modes when offset >= total:
		//
		// (A) offset ≈ total (ratio ~1): LastLevel was incorrectly set to the combined
		//     total instead of the offset. Reset offset to 0 to prevent double-counting.
		//
		// (B) offset/1000 < total: legacy Wh unit mismatch from MQTT sensors reporting in Wh.
		//     Before normalization was added, CheckTotalCounter was called with raw Wh values
		//     while InitInt always divides by 1000, so the offset was stored as Wh×1000 in
		//     LastLevel but read back as Wh while total was read as kWh. Scale offset by
		//     /1000 to migrate to kWh and persist the corrected LastLevel.
		//
		// (C) otherwise: unrecognised state — log and continue without destroying data.
		if ((m_CounterOffset > 0) && (m_nLastCounterValue > 0) && (m_CounterOffset >= m_nLastCounterValue))
		{
			if (m_CounterOffset <= m_nLastCounterValue * 1.001)
			{
				// (A) Genuine corruption: offset should never equal or exceed combined total
				_log.Log(LOG_ERROR, "CounterHelper: Detected corrupted counter data (offset %.3f >= total %.3f). Resetting offset to 0.", m_CounterOffset, m_nLastCounterValue);
				m_CounterOffset = 0;
				m_sql.safe_query("UPDATE DeviceStatus SET LastLevel=0, LastUpdate='%s' WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type=%d) AND (SubType=%d)",
					TimeToString(nullptr, TF_DateTime).c_str(),
					m_HwdID, m_szID.c_str(), m_Unit,
					m_devtype, m_subtype);
			}
			else if (m_CounterOffset / 1000.0 < m_nLastCounterValue)
			{
				// (B) Legacy MQTT Wh sensor: offset is in Wh but total is in kWh (factor ~1000).
				// Divide offset by 1000 to convert to kWh and persist the corrected value.
				m_CounterOffset /= 1000.0;
				_log.Log(LOG_STATUS, "CounterHelper: Device %d (%s): migrating legacy Wh offset to kWh (%.3f kWh). Updating LastLevel.",
					m_DeviceIdx, m_DeviceName.c_str(), m_CounterOffset);
				m_sql.safe_query("UPDATE DeviceStatus SET LastLevel=%lld, LastUpdate='%s' WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type=%d) AND (SubType=%d)",
					static_cast<long long int>(m_CounterOffset * 1000.0), TimeToString(nullptr, TF_DateTime).c_str(),
					m_HwdID, m_szID.c_str(), m_Unit,
					m_devtype, m_subtype);
			}
			else
			{
				// (C) Unknown state — log for diagnostics but do not reset data
				_log.Log(LOG_STATUS, "CounterHelper: Device %d (%s): unexpected offset (%.3f) >= total (%.3f); continuing without reset.",
					m_DeviceIdx, m_DeviceName.c_str(), m_CounterOffset, m_nLastCounterValue);
			}
		}
	}

	m_bInitialized = true;
}

double CounterHelper::CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const int NodeID, const int ChildID, const uint8_t Unit, const double mtotal, bool& bLooped)
{
	if (pHardwareBase == nullptr)
		return 0;
	if (!m_bInitialized)
		Init(pHardwareBase, NodeID, ChildID, Unit);
	return CheckTotalCounter(mtotal, bLooped);
}

double CounterHelper::CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit, const double mtotal, bool& bLooped)
{
	if (pHardwareBase == nullptr)
		return 0;
	if (!m_bInitialized)
		Init(pHardwareBase, szDeviceID, Unit);
	return CheckTotalCounter(mtotal, bLooped);
}

double CounterHelper::CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const int NodeID, const int ChildID, const uint8_t Unit, const double mtotal)
{
	bool bDummyLooped = false;
	return CheckTotalCounter(pHardwareBase, NodeID, ChildID, Unit, mtotal, bDummyLooped);
}

double CounterHelper::CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit, const double mtotal)
{
	bool bDummyLooped = false;
	return CheckTotalCounter(pHardwareBase, szDeviceID, Unit, mtotal, bDummyLooped);
}

bool CounterHelper::IsReset(const double mtotal) const
{
	if ((m_nLastCounterValue == 0) || (m_CounterOffset + mtotal >= m_nLastCounterValue - COUNTER_RESET_TOLERANCE_KWH))
		return false;
	if (!m_bMayDecrease)
		return true;
	const double previousReading = m_nLastCounterValue - m_CounterOffset;
	// also for a short run: an air conditioner counts from 0 again at every power on
	return (mtotal >= 0) && (mtotal < previousReading / 2);
}

// A reset that was confirmed shortly ago is undone when the old counter value turns up again. A replayed
// (retained) reading can be that value too, so it is checked for both kinds of reading.
void CounterHelper::TryUndoReset(const double mtotal)
{
	if (m_bCanUndoReset && (mytime(nullptr) - m_resetTime > COUNTER_RESTORE_WINDOW_SECONDS))
		m_bCanUndoReset = false;
	if (m_bCanUndoReset
		&& (m_previousValue < m_valueBeforeReset / 2)
		&& (mtotal >= m_valueBeforeReset - COUNTER_RESET_TOLERANCE_KWH)
		&& (mtotal <= m_valueBeforeReset + COUNTER_RESTORE_MARGIN_KWH))
	{
		// not a reset after all: continue from the total we have, never below it
		m_CounterOffset = std::max(m_offsetBeforeReset, m_nLastCounterValue - mtotal);
		m_bCanUndoReset = false;
		m_bPendingReset = false;
		_log.Log(LOG_STATUS, "CounterHelper: Device %d (%s): counter is back at %.3f kWh, undoing the reset", m_DeviceIdx, m_DeviceName.c_str(), mtotal);
		StoreOffset();
	}
}

double CounterHelper::PeekTotalCounter(CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit, const double mtotal)
{
	if (pHardwareBase == nullptr)
		return 0;
	if (!m_bInitialized)
		Init(pHardwareBase, szDeviceID, Unit);
	if (mtotal != 0)
		TryUndoReset(mtotal);
	const double rTotal = m_CounterOffset + mtotal;
	if ((mtotal == 0) || IsReset(mtotal))
		return m_nLastCounterValue;
	// this is what gets stored, so a later reading may not end up below it
	if ((rTotal > m_nLastCounterValue) || m_bMayDecrease)
		m_nLastCounterValue = rTotal;
	return rTotal;
}

double CounterHelper::CheckTotalCounter(const double mtotal, bool& bLooped)
{
	if (mtotal == 0)
	{
/*
		if (m_nLastCounterValue >= 0.0005)
		{
			_log.Log(LOG_STATUS, "CounterHelper: Device %d (%s): Received 0 reading, returning cached value (%.3f) to avoid DB corruption", m_DeviceIdx, m_DeviceName.c_str(), m_nLastCounterValue);
		}
*/
		m_bSawZero = m_bMayDecrease;
		return m_nLastCounterValue; //ignore 0 readings, return last known value to avoid corrupting the DB
	}

	// A total that may go down is only reset on a clear fall, which a short run does not give. A device
	// that sends 0 when it starts again does: a small, lower reading after that 0 is a new run.
	if (m_bSawZero)
	{
		m_bSawZero = false;
		const double previousReading = m_nLastCounterValue - m_CounterOffset;
		if ((mtotal > 0) && (mtotal < previousReading - COUNTER_RESET_TOLERANCE_KWH)
			&& ((mtotal <= COUNTER_RESTORE_MARGIN_KWH) || (mtotal <= previousReading / 2)))
		{
			m_bPendingReset = true;
			m_pendingOffset = m_nLastCounterValue;
		}
	}

	TryUndoReset(mtotal);
	m_previousValue = mtotal;

	double rTotal = m_CounterOffset + mtotal;

	// A reading below the total is only a reset when the next one is below it too. No time limit: a
	// device that restarts (firmware update) or rarely reports can take long to send that next reading.
	if (m_bPendingReset)
	{
		m_bPendingReset = false;

		if ((rTotal < m_nLastCounterValue - COUNTER_RESET_TOLERANCE_KWH) && (m_nLastCounterValue != 0))
		{
			// Counter is still below the expected value on second consecutive reading
			// This confirms a genuine counter reset
			bLooped = true;
			m_offsetBeforeReset = m_CounterOffset;
			m_valueBeforeReset = m_pendingOffset - m_CounterOffset;
			m_bCanUndoReset = (m_valueBeforeReset >= 2 * COUNTER_RESTORE_MARGIN_KWH);
			m_resetTime = mytime(nullptr);
			m_CounterOffset = m_pendingOffset;

			StoreOffset();

			rTotal = m_CounterOffset + mtotal;
		}
		// else: counter recovered to expected value, the drop was temporary - no offset needed
	}
	else if (IsReset(mtotal))
	{
		// Counter value decreased - potential reset, but wait for next reading to confirm
		m_bPendingReset = true;
		m_pendingOffset = m_nLastCounterValue;

		// Return last known good value while waiting for confirmation
		return m_nLastCounterValue;
	}

	m_nLastCounterValue = rTotal;
	return rTotal;
}

void CounterHelper::StoreOffset()
{
	m_sql.safe_query("UPDATE DeviceStatus SET LastLevel=%lld, LastUpdate='%s' WHERE (HardwareID==%d) AND (DeviceID=='%q') AND (Unit==%d) AND (Type=%d) AND (SubType=%d)",
		static_cast<long long int>(m_CounterOffset * 1000.0), TimeToString(nullptr, TF_DateTime).c_str(),
		m_HwdID, m_szID.c_str(), m_Unit,
		m_devtype, m_subtype);
}
