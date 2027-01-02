#pragma once
#include <string>
#include <cstdint>
#include <ctime>

class CDomoticzHardwareBase;

class CounterHelper
{
public:
	CounterHelper();
	~CounterHelper();
	double CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const int NodeID, const int ChildID, const uint8_t Unit, const double mtotal, bool &bLooped);
	double CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit, const double mtotal, bool& bLooped);
	double CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const int NodeID, const int ChildID, const uint8_t Unit, const double mtotal);
	double CheckTotalCounter(CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit, const double mtotal);
	// The total for a replayed (retained) reading: it never counts as a sign of a reset
	double PeekTotalCounter(CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit, const double mtotal);
	void Reset();
	// For a total that may go down (a net meter): only a fall to less than half the reading, or a small reading after a 0, is a reset
	void SetMayDecrease(const bool bMayDecrease) { m_bMayDecrease = bMayDecrease; }
	double GetCounterOffset() const { return m_CounterOffset; }
	double GetLastCounterValue() const { return m_nLastCounterValue; }
	void SetType(const int devtype, const int subtype);
private:
	void Init(const CDomoticzHardwareBase* pHardwareBase, const int NodeID, const int ChildID, const uint8_t Unit = 1);
	void Init(const CDomoticzHardwareBase* pHardwareBase, const std::string& szDeviceID, const uint8_t Unit = 1);
	void InitInt();
	void StoreOffset();
	bool IsReset(const double mtotal) const;
	void TryUndoReset(const double mtotal);
	double CheckTotalCounter(const double mtotal, bool &bLooped);

	bool m_bInitialized = false;
	int m_HwdID = 0;
	uint8_t m_Unit = 1;

	std::string m_szID;
	int m_DeviceIdx = 0;
	std::string m_DeviceName;

	double m_CounterOffset = 0;
	double m_nLastCounterValue = 0;
	double m_value_multiply = 1000.0;

	bool m_bMayDecrease = false;
	bool m_bPendingReset = false;
	bool m_bSawZero = false;
	double m_pendingOffset = 0;

	// the last confirmed reset, kept to undo it when the old counter value turns up again
	bool m_bCanUndoReset = false;
	time_t m_resetTime = 0;
	double m_offsetBeforeReset = 0;
	double m_valueBeforeReset = 0;
	double m_previousValue = 0;

	int m_devtype;
	int m_subtype;
};

