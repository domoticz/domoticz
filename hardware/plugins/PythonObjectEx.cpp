#include "stdafx.h"

//
//	Domoticz Plugin System - Dnpwwo, 2021
//
#ifdef ENABLE_PYTHON

#include "../../main/Logger.h"
#include "../../main/SQLHelper.h"
#include "../../hardware/hardwaretypes.h"
#include "../../main/mainstructs.h"
#include "../../main/mainworker.h"
#include "../../main/EventSystem.h"
#include "../../notifications/NotificationHelper.h"
#include "Plugins.h"
#include "PythonObjectEx.h"
#include "PluginMessages.h"
#include "PluginProtocols.h"
#include "PluginTransports.h"
#include <datetime.h>
#include "PythonPluginUtils.h"

namespace Plugins {

	// The adjustment fields follow the device edit dialog (setused): a multiplier of 0 is stored as 1.
	// Returns false, after logging it, when a value cannot be stored (NaN or infinity).
	static bool NormalizeUnitAdjustments(CPlugin *pPlugin, const int iUnit, float &fAdjustment, float &fMultiplier, float &fAdjustment2, float &fMultiplier2)
	{
		if (!std::isfinite(fAdjustment) || !std::isfinite(fMultiplier) || !std::isfinite(fAdjustment2) || !std::isfinite(fMultiplier2))
		{
			pPlugin->Log(LOG_ERROR, "Unit %d: Adjustment, Multiplier, Adjustment2 and Multiplier2 must be finite numbers, so they are not stored.", iUnit);
			return false;
		}
		if (fMultiplier == 0.0F)
			fMultiplier = 1.0F;
		if (fMultiplier2 == 0.0F)
			fMultiplier2 = 1.0F;
		return true;
	}

	extern struct PyModuleDef DomoticzExModuleDef;

	void CDeviceEx_dealloc(CDeviceEx *self)
	{
		Py_XDECREF(self->DeviceID);
		Py_XDECREF(self->m_UnitDict);

		PyNewRef	pType = PyObject_Type((PyObject*)self);
		freefunc pFree = (freefunc)PyType_GetSlot(pType, Py_tp_free);
		pFree((PyObject*)self);
	}

	PyObject *CDeviceEx_new(PyTypeObject *type, PyObject *args, PyObject *kwds)
	{
		allocfunc pAlloc = (allocfunc)PyType_GetSlot(type, Py_tp_alloc);
		CDeviceEx* self = (CDeviceEx*)pAlloc(type, 0);

		try
		{
			if (self == nullptr)
			{
				_log.Log(LOG_ERROR, "%s: Self is NULL.", __func__);
			}
			else
			{
				self->DeviceID = PyUnicode_FromString("");
				if (self->DeviceID == nullptr)
				{
					Py_DECREF(self);
					return nullptr;
				}
			}
		}
		catch (std::exception *e)
		{
			_log.Log(LOG_ERROR, "%s: Execption thrown: %s", __func__, e->what());
		}
		catch (...)
		{
			_log.Log(LOG_ERROR, "%s: Unknown execption thrown", __func__);
		}
		return (PyObject *)self;
	}

	int CDeviceEx_init(CDeviceEx *self, PyObject *args, PyObject *kwds)
	{
		const char *DeviceID = nullptr;

		try
		{
			PyBorrowedRef pModule = CPlugin::FindPyModule("DomoticzEx");
			if (!pModule)
			{
				_log.Log(LOG_ERROR, "(%s) DomoticzEx module not found in interpreter.", __func__);
				return 0;
			}

			module_state *pModState = ((struct module_state *)PyModule_GetState(pModule));
			if (!pModState)
			{
				_log.Log(LOG_ERROR, "(%s) unable to obtain module state.", __func__);
				return 0;
			}

			if (!pModState->pPlugin)
			{
				_log.Log(LOG_ERROR, "(%s) illegal operation, Plugin has not started yet.", __func__);
				return 0;
			}

			// Normal case of DeviceEx creation by DeviceID
			// All parameter names in lowercase for case-insensitive matching
			static char *kwlist[] = { "deviceid", nullptr };

			if (!PyArg_ParseTupleAndNormalizedKeywords(args, kwds, "s", kwlist, &DeviceID))
			{
				pModState->pPlugin->Log(LOG_ERROR, R"(Expected: myVar = Domoticz.DeviceEx(DeviceID='xxxx'). Note: Parameter names are case-insensitive.)");
				pModState->pPlugin->LogPythonException(__func__);
			}
			else
			{
				Py_DECREF(self->DeviceID);
				if (DeviceID)
				{
					self->DeviceID = PyUnicode_FromString(DeviceID);
				}
				self->m_UnitDict = (PyObject *)PyDict_New();
			}

			return true;
		}
		catch (std::exception *e)
		{
			_log.Log(LOG_ERROR, "%s: Execption thrown: %s", __func__, e->what());
		}
		catch (...)
		{
			_log.Log(LOG_ERROR, "%s: Unknown execption thrown", __func__);
		}

		return false;
	}

	PyObject *CDeviceEx_refresh(CDeviceEx *self)
	{
		module_state *pModState = CPlugin::FindModule();
		if (!pModState)
		{
			_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
			Py_RETURN_NONE;
		}

		if (!pModState->pPlugin)
		{
			_log.Log(LOG_ERROR, "(%s) illegal operation, Plugin has not started yet.", __func__);
			Py_RETURN_NONE;
		}

		// Populate the unit dictionary if there are any
		std::string DeviceID = PyBorrowedRef(self->DeviceID);
		std::vector<std::vector<std::string>> result;
		
		Py_BEGIN_ALLOW_THREADS
		result = m_sql.safe_query("SELECT Name, Unit FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%s')", pModState->pPlugin->m_HwdID, DeviceID.c_str());
		Py_END_ALLOW_THREADS
		if (!result.empty())
		{

			// Create Unit objects and add the Units dictionary with Unit number as the key
			for (auto itt = result.begin(); itt != result.end(); ++itt)
			{
				std::vector<std::string> sd = *itt;

				PyNewRef nrArgList = Py_BuildValue("(ssi)", sd[0].c_str(), DeviceID.c_str(), atoi(sd[1].c_str()));
				if (!nrArgList)
				{
					pModState->pPlugin->Log(LOG_ERROR, "Building device argument list failed for key %s/%s.", sd[0].c_str(), sd[1].c_str());
					goto Error;
				}
				PyNewRef pUnit = PyObject_CallObject((PyObject *)pModState->pUnitClass, nrArgList);
				if (!pUnit)
				{
					pModState->pPlugin->Log(LOG_ERROR, "Unit object creation failed for key %d.", atoi(sd[0].c_str()));
					goto Error;
				}

				// Add the object to the dictionary
				PyNewRef pKey = PyLong_FromLong(atoi(sd[1].c_str()));
				if (PyDict_SetItem((PyObject *)self->m_UnitDict, pKey, pUnit) == -1)
				{
					pModState->pPlugin->Log(LOG_ERROR, "Failed to add key '%s' to Unit dictionary.", std::string(pKey).c_str());
					goto Error;
				}

				// Force the object to refresh from the database
				PyNewRef pRefresh = PyObject_GetAttrString(pUnit, "Refresh");
				if (pRefresh && PyCallable_Check(pRefresh))
				{
					PyNewRef pReturnValue = PyObject_CallObject(pRefresh, NULL);
				}
				else
				{
					pModState->pPlugin->Log(LOG_ERROR, "Failed to refresh object '%s', method missing or not callable.", std::string(pKey).c_str());
				}
			}
		}
	Error:
		Py_RETURN_NONE;
	}

	PyObject *CDeviceEx_str(CDeviceEx *self)
	{
		PyObject *pRetVal = PyUnicode_FromFormat("DeviceID: '%U', Units: %d", self->DeviceID, PyDict_Size((PyObject*)self->m_UnitDict));
		return pRetVal;
	}

	bool CDeviceEx::isInstance(PyObject *pObject)
	{
		if (pObject)
		{
			PyBorrowedRef brModule = CPlugin::FindPyModule("DomoticzEx");
			if (brModule)
			{
				module_state* pModState = ((struct module_state*)PyModule_GetState(brModule));
				if (pModState)
				{
					int isDevice = PyObject_IsInstance(pObject, (PyObject*)pModState->pDeviceClass);
					if (isDevice == -1)
					{
						_log.Log(LOG_ERROR, "%s: Error determining type of Python object", __func__);
						if (PyErr_Occurred())
						{
							PyErr_Clear();
						}
					}
					else if (isDevice)
					{
						return true;
					}
				}
			}
		}

		return false;
	}

	void CUnitEx_dealloc(CUnitEx *self)
	{
		Py_XDECREF(self->Name);
		Py_XDECREF(self->LastUpdate);
		Py_XDECREF(self->Description);
		Py_XDECREF(self->sValue);
		PyDict_Clear(self->Options);
		Py_XDECREF(self->Options);
		Py_XDECREF(self->Color);
		Py_XDECREF(self->Parent);

		PyNewRef	pType = PyObject_Type((PyObject*)self);
		freefunc pFree = (freefunc)PyType_GetSlot(pType, Py_tp_free);
		pFree((PyObject*)self);
	}

	PyObject *CUnitEx_new(PyTypeObject *type, PyObject *args, PyObject *kwds)
	{
		allocfunc pAlloc = (allocfunc)PyType_GetSlot(type, Py_tp_alloc);
		CUnitEx *self = (CUnitEx*)pAlloc(type, 0);

		try
		{
			if (self == nullptr)
			{
				_log.Log(LOG_ERROR, "%s: Self is NULL.", __func__);
			}
			else
			{
				self->Unit = 0;
				self->Type = 0;
				self->SubType = 0;
				self->SwitchType = 0;
				self->ID = -1;
				self->LastLevel = 0;
				self->Name = PyUnicode_FromString("");
				if (self->Name == nullptr)
				{
					Py_DECREF(self);
					return nullptr;
				}
				self->LastUpdate = PyUnicode_FromString("");
				if (self->LastUpdate == nullptr)
				{
					Py_DECREF(self);
					return nullptr;
				}
				self->nValue = 0;
				self->SignalLevel = 12;
				self->BatteryLevel = 255;
				self->sValue = PyUnicode_FromString("");
				if (self->sValue == nullptr)
				{
					Py_DECREF(self);
					return nullptr;
				}
				self->Image = 0;
				self->Options = (PyObject*)PyDict_New();
				self->Used = 0;
				self->Description = PyUnicode_FromString("");
				if (self->Description == nullptr)
				{
					Py_DECREF(self);
					return nullptr;
				}
				self->Color = PyUnicode_FromString("");
				if (self->Color == nullptr)
				{
					Py_DECREF(self);
					return nullptr;
				}
				// Match the DeviceStatus column defaults, so Create() of a Unit that never sets them stores the same values
				self->Adjustment = 0.0F;
				self->Multiplier = 1.0F;
				self->Adjustment2 = 0.0F;
				self->Multiplier2 = 1.0F;
				self->LoadedAdjustment = self->Adjustment;
				self->LoadedMultiplier = self->Multiplier;
				self->LoadedAdjustment2 = self->Adjustment2;
				self->LoadedMultiplier2 = self->Multiplier2;
				self->Parent = nullptr;
			}
		}
		catch (std::exception *e)
		{
			_log.Log(LOG_ERROR, "%s: Execption thrown: %s", __func__, e->what());
		}
		catch (...)
		{
			_log.Log(LOG_ERROR, "%s: Unknown execption thrown", __func__);
		}
		return (PyObject *)self;
	}

	int CUnitEx_init(CUnitEx *self, PyObject *args, PyObject *kwds)
	{
		char *Name = nullptr;
		char *DeviceID = nullptr;
		int Unit = -1;
		char *TypeName = nullptr;
		int Type = -1;
		int SubType = -1;
		int SwitchType = -1;
		int Image = -1;
		PyObject *Options = nullptr;
		int Used = -1;
		char *Description = nullptr;
		// All parameter names in lowercase for case-insensitive matching
		static char *kwlist[] = { "name", "deviceid", "unit", "typename", "type", "subtype", "switchtype", "image", "options", "used", "description", nullptr };

		try
		{
			PyBorrowedRef pModule = CPlugin::FindPyModule("DomoticzEx");
			if (!pModule)
			{
				_log.Log(LOG_ERROR, "(%s) Domoticz module not found in interpreter.", __func__);
				return 0;
			}

			module_state *pModState = ((struct module_state *)PyModule_GetState(pModule));
			if (!pModState)
			{
				_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
				return 0;
			}

			if (!pModState->pPlugin)
			{
				_log.Log(LOG_ERROR, "(%s) Illegal operation, Plugin has not started yet.", __func__);
				return 0;
			}

				// otherwise a new Unit is being created
			if (PyArg_ParseTupleAndNormalizedKeywords(args, kwds, "ssi|siiiiOis", kwlist, &Name, &DeviceID, &Unit, &TypeName, &Type, &SubType, &SwitchType, &Image, &Options, &Used, &Description))
			{
				char szID[40];
				if (Name)
				{
					Py_DECREF(self->Name);
					self->Name = PyUnicode_FromString(Name);
				}
				if (Description)
				{
					Py_DECREF(self->Description);
					self->Description = PyUnicode_FromString(Description);
				}
				if ((Unit > 0) && (Unit < 256))
				{
					self->Unit = Unit;
				}
				else
				{
					_log.Log(LOG_ERROR, "(%s) Illegal Unit number (%d), valid values range from 1 to 255.", __func__, Unit);
					return 0;
				}
				if (!DeviceID)
				{
					sprintf(szID, "%04X%04X", pModState->pPlugin->m_HwdID, self->Unit); // Generate a Device ID if one was not supplied
					DeviceID = &szID[0];
				}
				if (!pModState->pPlugin->m_DeviceDict)
				{
					// Match the other error paths in this tp_init: log and return 0. The codebase
					// loads Python dynamically and the shim does not expose PyExc_* data symbols,
					// so raising a Python exception here is not possible.
					_log.Log(LOG_ERROR, "(%s) Device dictionary unavailable, plugin is stopping.", __func__);
					return 0;
				}
				self->Parent = PyDict_GetItemString((PyObject *)pModState->pPlugin->m_DeviceDict, DeviceID);
				if (self->Parent)
				{
					Py_INCREF(self->Parent);
				}
				else
				{
					// Create a temporary one
					PyNewRef nrArgList = Py_BuildValue("(s)", DeviceID);
					if (!nrArgList)
					{
						_log.Log(LOG_ERROR, "Building device argument list failed for key '%s'.", DeviceID);
						return 0;
					}
					self->Parent = PyObject_CallObject((PyObject *)pModState->pDeviceClass, nrArgList);
					if (!self->Parent)
					{
						_log.Log(LOG_ERROR, "Device object creation failed for key '%s'.", DeviceID);
						return 0;
					}
				}
				if (TypeName)
				{
					std::string sValue;
					maptypename(std::string(TypeName), self->Type, self->SubType, self->SwitchType, sValue, Options, self->Options);
					Py_DECREF(self->sValue);
					self->sValue = PyUnicode_FromString(sValue.c_str());
				}
				if ((Type != -1) && Type)
					self->Type = Type;
				if ((SubType != -1) && SubType)
					self->SubType = SubType;
				if (SwitchType != -1)
					self->SwitchType = SwitchType;
				// Set default sValue for device types that require non-empty initial values
				// when created by numeric Type/SubType (bypassing maptypename)
				if (self->Type == pTypeGeneral && self->SubType == sTypeKwh)
				{
					std::string currentSValue = PyBorrowedRef(self->sValue);
					if (currentSValue.empty())
					{
						Py_DECREF(self->sValue);
						self->sValue = PyUnicode_FromString("0;0.0");
					}
				}
				if (Image != -1)
					self->Image = Image;
				if (Used == 1)
					self->Used = Used;
				CopyPythonDictOptions(Options, self->Options, pModState->pPlugin, self->Unit);
			}
			else
			{
				pModState->pPlugin->Log(LOG_ERROR, R"(Expected: myVar = DomoticzEx.Unit(Name="myDevice", DeviceID="", Unit=0, TypeName="", Type=0, SubType=0, SwitchType=0, Image=0, Options={}, Used=1, Description=""). Note: Parameter names are case-insensitive.)");
				pModState->pPlugin->LogPythonException(__func__);
			}

		}
		catch (std::exception *e)
		{
			_log.Log(LOG_ERROR, "%s: Execption thrown: %s", __func__, e->what());
		}
		catch (...)
		{
			_log.Log(LOG_ERROR, "%s: Unknown execption thrown", __func__);
		}

		return 0;
	}

	PyObject *CUnitEx_refresh(CUnitEx *self)
	{
		module_state *pModState = CPlugin::FindModule();
		if (!pModState)
		{
			_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
			Py_RETURN_NONE;
		}

		if (!pModState->pPlugin)
		{
			_log.Log(LOG_ERROR, "(%s) illegal operation, Plugin has not started yet.", __func__);
			Py_RETURN_NONE;
		}

		if ((pModState->pPlugin) && (pModState->pPlugin->m_HwdID != -1) && (self->Unit != -1))
		{
			if (!(CDeviceEx*)self->Parent)
			{
				_log.Log(LOG_ERROR, "(%s) Unit is not associated with a Device.", __func__);
				Py_RETURN_NONE;
			}
			CDeviceEx *pDevice = (CDeviceEx*)self->Parent;
			std::string sDevice = PyBorrowedRef(pDevice->DeviceID);
			// load associated devices to make them available to python
			std::vector<std::vector<std::string>> result;
			
			Py_BEGIN_ALLOW_THREADS
			result = m_sql.safe_query("SELECT Unit, ID, Name, nValue, sValue, Type, SubType, SwitchType, LastLevel, CustomImage, SignalLevel, BatteryLevel, LastUpdate, Options, "
						  "Description, Color, Used, AddjValue, AddjMulti, AddjValue2, AddjMulti2 FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%s') AND (Unit==%d) ORDER BY Unit ASC",
						  pModState->pPlugin->m_HwdID, sDevice.c_str(), self->Unit);
			Py_END_ALLOW_THREADS
			if (!result.empty())
			{
				for (const auto &sd : result)
				{
					self->Unit = atoi(sd[0].c_str());
					self->ID = atoi(sd[1].c_str());
					Py_XDECREF(self->Name);
					self->Name = PyUnicode_FromString(sd[2].c_str());
					self->nValue = atoi(sd[3].c_str());
					Py_XDECREF(self->sValue);
					self->sValue = PyUnicode_FromString(sd[4].c_str());
					self->Type = atoi(sd[5].c_str());
					self->SubType = atoi(sd[6].c_str());
					self->SwitchType = atoi(sd[7].c_str());
					self->LastLevel = atoi(sd[8].c_str());
					self->Image = atoi(sd[9].c_str());
					self->SignalLevel = atoi(sd[10].c_str());
					self->BatteryLevel = atoi(sd[11].c_str());
					Py_XDECREF(self->LastUpdate);
					self->LastUpdate = PyUnicode_FromString(sd[12].c_str());
					PyDict_Clear(self->Options);
					if (!sd[13].empty())
					{
						if (self->SubType == sTypeCustom)
						{
							PyDict_SetItemString(self->Options, "Custom", PyUnicode_FromString(sd[13].c_str()));
						}
						else
						{
							std::map<std::string, std::string> mpOptions;
							Py_BEGIN_ALLOW_THREADS 
							mpOptions = m_sql.BuildDeviceOptions(sd[13], true);
							Py_END_ALLOW_THREADS
							for (const auto &opt : mpOptions)
							{
								PyNewRef pKeyDict = PyUnicode_FromString(opt.first.c_str());
								PyNewRef pValueDict = PyUnicode_FromString(opt.second.c_str());
								if (PyDict_SetItem(self->Options, pKeyDict, pValueDict) == -1)
								{
									_log.Log(LOG_ERROR, "(%s) Failed to refresh Options dictionary for Hardware/Unit combination (%d:%d).",
										 pModState->pPlugin->m_Name.c_str(), pModState->pPlugin->m_HwdID, self->Unit);
									break;
								}
							}
						}
					}
					Py_XDECREF(self->Description);
					self->Description = PyUnicode_FromString(sd[14].c_str());
					Py_XDECREF(self->Color);
					self->Color = PyUnicode_FromString(NormalizeDeviceColor(sd[15]).c_str());
					self->Used = atoi(sd[16].c_str());
					self->Adjustment = static_cast<float>(atof(sd[17].c_str()));
					self->Multiplier = static_cast<float>(atof(sd[18].c_str()));
					self->Adjustment2 = static_cast<float>(atof(sd[19].c_str()));
					self->Multiplier2 = static_cast<float>(atof(sd[20].c_str()));
					self->LoadedAdjustment = self->Adjustment;
					self->LoadedMultiplier = self->Multiplier;
					self->LoadedAdjustment2 = self->Adjustment2;
					self->LoadedMultiplier2 = self->Multiplier2;
				}
			}
		}
		else
		{
			_log.Log(LOG_ERROR, "Device refresh failed, Device object is not associated with a plugin.");
		}

		Py_RETURN_NONE;
	}

	PyObject *CUnitEx_insert(CUnitEx *self)
	{
		module_state *pModState = CPlugin::FindModule();
		if (!pModState)
		{
			_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
			Py_RETURN_NONE;
		}

		if (pModState->pPlugin)
		{
			std::string sName = PyBorrowedRef(self->Name);
			if (!(CDeviceEx*)self->Parent)
			{
				_log.Log(LOG_ERROR, "(%s) Unit is not associated with a Device.", __func__);
				Py_RETURN_NONE;
			}
			CDeviceEx *pDevice = (CDeviceEx *)self->Parent;
			std::string sDeviceID = PyBorrowedRef(pDevice->DeviceID);
			if (self->ID == -1)
			{
				if (pModState->pPlugin->m_bDebug & PDM_DEVICE)
				{
					pModState->pPlugin->Debug(DEBUG_PYTHON, "(%s) Creating Unit '%s'.", pModState->pPlugin->m_Name.c_str(), sName.c_str());
				}

				if (!m_sql.m_bAcceptNewHardware)
				{
					pModState->pPlugin->Log(LOG_ERROR, "(%s) Unit creation failed, Domoticz settings prevent accepting new devices.", pModState->pPlugin->m_Name.c_str());
				}
				else
				{
					std::vector<std::vector<std::string>> result;
					{
						PyAllowThreads gil;
						result = m_sql.safe_query("SELECT Name FROM DeviceStatus WHERE (HardwareID==%d) AND (DeviceID=='%s') AND (Unit==%d)", pModState->pPlugin->m_HwdID, sDeviceID.c_str(), self->Unit);
					}
					if (result.empty())
					{
						std::string sValue = PyBorrowedRef(self->sValue);
						std::string sColor = NormalizeDeviceColor(std::string(PyBorrowedRef(self->Color)));
						std::string sLongName = sName;
						std::string sDescription = PyBorrowedRef(self->Description);
						std::string sOptionValue = "";

						// Support weird legacy 'custom' options
						//if ((self->SubType == sTypeCustom) && (PyDict_Size(self->Options) > 0))
						//{
						//	PyBorrowedRef pValueDict = PyDict_GetItemString(self->Options, "Custom");
						//	if (pValueDict)
						//		sOptionValue = (std::string)pValueDict;
						//}

						if (PyDict_Size(self->Options) > 0)
						{
							if (self->SubType != sTypeCustom)
							{
								PyBorrowedRef	pKeyDict, pValueDict;
								Py_ssize_t pos = 0;
								std::map<std::string, std::string> mpOptions;
								while (PyDict_Next(self->Options, &pos, &pKeyDict, &pValueDict))
								{
									std::string sOptionName = pKeyDict;
									std::string sOptionValue = pValueDict;
									mpOptions.insert(std::pair<std::string, std::string>(sOptionName, sOptionValue));
								}
								sOptionValue = m_sql.FormatDeviceOptions(mpOptions);
							}
							else
							{
								PyBorrowedRef pValue = PyDict_GetItemString(self->Options, "Custom");
								if (pValue)
								{
									sOptionValue = (std::string)pValue;
								}
							}
						}

						// All Python-derived values are in C++ types above — safe to release GIL.
						// Capture TimeToString in a named variable to avoid passing a dangling
						// .c_str() pointer from a temporary into safe_query.
						std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);
						float fAdjustment = self->Adjustment;
						float fMultiplier = self->Multiplier;
						float fAdjustment2 = self->Adjustment2;
						float fMultiplier2 = self->Multiplier2;
						if (!NormalizeUnitAdjustments(pModState->pPlugin, self->Unit, fAdjustment, fMultiplier, fAdjustment2, fMultiplier2))
						{
							fAdjustment = 0.0F;
							fMultiplier = 1.0F;
							fAdjustment2 = 0.0F;
							fMultiplier2 = 1.0F;
						}
						{
							PyAllowThreads gil;
							m_sql.safe_query("INSERT INTO DeviceStatus "
								"(HardwareID, OrgHardwareID, DeviceID, Unit, Type, SubType, SwitchType, Used, SignalLevel, BatteryLevel, Name, nValue, sValue, CustomImage, Description, Color, Options, LastUpdate, AddjValue, AddjMulti, AddjValue2, AddjMulti2) "
								"VALUES (%d, %d,'%q',%d,%d,%d,%d,%d,%d,%d,'%q',%d,'%q',%d,'%q','%q','%q','%q',%.9g,%.9g,%.9g,%.9g)",
								pModState->pPlugin->m_HwdID,
								0,
								sDeviceID.c_str(),
								self->Unit,
								self->Type,
								self->SubType,
								self->SwitchType,
								self->Used,
								self->SignalLevel,
								self->BatteryLevel,
								sName.c_str(),
								self->nValue,
								sValue.c_str(),
								self->Image,
								sDescription.c_str(),
								sColor.c_str(),
								sOptionValue.c_str(),
								sLastUpdate.c_str(),
								fAdjustment,
								fMultiplier,
								fAdjustment2,
								fMultiplier2);
							result = m_sql.safe_query("SELECT ID FROM DeviceStatus WHERE (HardwareID==%d) AND (OrgHardwareID==0) AND (DeviceID=='%s') AND (Unit==%d)", pModState->pPlugin->m_HwdID, sDeviceID.c_str(), self->Unit);
							// Assign self->ID inside the guard so no other Python thread
							// can observe a stale value between the SELECT and the assignment.
							if (!result.empty())
								self->ID = atoi(result[0][0].c_str());
						}
						if (!result.empty())
						{

							if (!pModState->pPlugin->m_DeviceDict)
							{
								pModState->pPlugin->Log(LOG_ERROR, "(%s) device dictionary unavailable, plugin is stopping.", pModState->pPlugin->m_PluginKey.c_str());
								Py_RETURN_NONE;
							}

							// Check the parent device is in the plugin dictionary (can happen if this Unit has just been created)
							if (!PyDict_Contains((PyObject *)pModState->pPlugin->m_DeviceDict, pDevice->DeviceID))
							{
								if (PyDict_SetItem((PyObject *)pModState->pPlugin->m_DeviceDict, pDevice->DeviceID, self->Parent) == -1)
								{
									pModState->pPlugin->Log(LOG_ERROR, "(%s) failed to add key '%s' to device dictionary.", pModState->pPlugin->m_PluginKey.c_str(),
												sDeviceID.c_str());
								}
							}
							else
							{
								// otherwise update the parent if required
								PyBorrowedRef pParent = PyDict_GetItem((PyObject *)pModState->pPlugin->m_DeviceDict, pDevice->DeviceID);
								if (self->Parent != pParent)
								{
									// PyDict_GetItem returns a borrowed reference, so take our own
									// reference before storing it; dealloc will Py_XDECREF it later.
									Py_DECREF(self->Parent);
									self->Parent = pParent;
									Py_INCREF(self->Parent);
								}
							}

							// Now insert the Unit in the Parent's Units diction
							PyNewRef pKey = PyLong_FromLong(self->Unit);
							if (PyDict_SetItem((PyObject *)((CDeviceEx*)self->Parent)->m_UnitDict, pKey, (PyObject *)self) == -1)
							{
								pModState->pPlugin->Log(LOG_ERROR, "(%s) failed to add unit '%d' to device dictionary.", pModState->pPlugin->m_Name.c_str(),
											self->Unit);
								Py_RETURN_NONE;
							}

							// Refresh DeviceStatus data to ensure it is usable straight away
							PyNewRef	pRetVal = CUnitEx_refresh(self);
						}
						else
						{
							pModState->pPlugin->Log(LOG_ERROR, "(%s) Unit creation failed, Hardware/DeviceID/Unit combination (%d/%s/%d) not found in Domoticz.",
										pModState->pPlugin->m_Name.c_str(), pModState->pPlugin->m_HwdID, sDeviceID.c_str(), self->Unit);
						}
					}
					else
					{
						pModState->pPlugin->Log(LOG_ERROR, "(%s) Unit creation failed, Hardware/DeviceID/Unit combination (%d/%s/%d) already exists in Domoticz.",
									pModState->pPlugin->m_Name.c_str(), pModState->pPlugin->m_HwdID, sDeviceID.c_str(), self->Unit);
					}
				}
			}
			else
			{
				pModState->pPlugin->Log(LOG_ERROR, "(%s) Unit creation failed, '%s' already exists in Domoticz with Device ID '%d'.", pModState->pPlugin->m_Name.c_str(), sName.c_str(), self->ID);
			}
		}
		else
		{
			_log.Log(LOG_ERROR, "Unit creation failed, Device object is not associated with a plugin.");
		}

		Py_RETURN_NONE;
	}

	PyObject *CUnitEx_update(CUnitEx *self, PyObject *args, PyObject *kwds)
	{
		module_state *pModState = CPlugin::FindModule();
		if (!pModState)
		{
			_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
			Py_RETURN_NONE;
		}

		if (pModState->pPlugin)
		{
			char *TypeName = nullptr;
			int bWriteLog = false;
			int bUpdateProperties = false;
			int bUpdateOptions = false;
			int bSuppressTriggers = false;

			static char *kwlist[] = { "log", "typename", "updateproperties", "updateoptions", "suppresstriggers", nullptr };

			// Try to extract parameters needed to update device settings
			if (!PyArg_ParseTupleAndNormalizedKeywords(args, kwds, "|psppp", kwlist, &bWriteLog, &TypeName, &bUpdateProperties, &bUpdateOptions, &bSuppressTriggers))
			{
				pModState->pPlugin->Log(LOG_ERROR, "(%s) Failed to parse parameters: 'Log' and/or 'TypeName' and/or 'UpdateProperties' and/or 'UpdateOptions' and/or 'SuppressTriggers' expected. Note: Parameter names are case-insensitive.", __func__);
				pModState->pPlugin->LogPythonException(__func__);
				Py_RETURN_NONE;
			}

			if (!(CDeviceEx*)self->Parent)
			{
				_log.Log(LOG_ERROR, "(%s) Unit is not associated with a Device.", __func__);
				Py_RETURN_NONE;
			}
			CDeviceEx *pDevice = (CDeviceEx *)self->Parent;
			std::string sDeviceID = PyBorrowedRef(pDevice->DeviceID);
			std::string sID = std::to_string(self->ID);

			// Build representations of changeable fields (these may not be of the right type so be defensive)
			std::string sName = PyBorrowedRef(self->Name);
			std::string sDescription = PyBorrowedRef(self->Description);
			std::string sValue = PyBorrowedRef(self->sValue);
			std::string sColor = PyBorrowedRef(self->Color);
			sColor = NormalizeDeviceColor(sColor);
			int nValue = self->nValue;
			int iImage = self->Image;
			int iBatteryLevel = self->BatteryLevel;
			int iSignalLevel = self->SignalLevel;
			int iUsed = self->Used;
			int iType = self->Type;
			int iSubType = self->SubType;
			int iSwitchType = self->SwitchType;
			float fAdjustment = self->Adjustment;
			float fMultiplier = self->Multiplier;
			float fAdjustment2 = self->Adjustment2;
			float fMultiplier2 = self->Multiplier2;
			// Compared against the values loaded with the object, not against the database after the refresh below:
			// a field the plugin did not change must not overwrite a newer value saved from the edit dialog
			const float fLoadedAdjustment = self->LoadedAdjustment;
			const float fLoadedMultiplier = self->LoadedMultiplier;
			const float fLoadedAdjustment2 = self->LoadedAdjustment2;
			const float fLoadedMultiplier2 = self->LoadedMultiplier2;
			PyBorrowedRef pOptionsDict = self->Options;
			PyObject *OptionsTypeName = PyDict_New();
			if (OptionsTypeName == nullptr)
			{
				pModState->pPlugin->Log(LOG_ERROR, "(%s) Create dict failed.", __func__);
				pModState->pPlugin->LogPythonException(__func__);
				Py_RETURN_NONE;
			}

			// TypeName change - actually derives new Type, SubType and SwitchType values
			if (TypeName)
			{
				std::string stdsValue;
				maptypename(std::string(TypeName), iType, iSubType, iSwitchType, stdsValue, NULL, OptionsTypeName);

				// Reset nValue and sValue when changing device types
				nValue = 0;
				sValue = stdsValue;
			}

			if (bUpdateOptions) {
				// Options provided, assume change
				if (!pOptionsDict || (PyBorrowedRef(pOptionsDict).IsDict() && PyDict_Size(pOptionsDict) < 1)) {
					pOptionsDict = OptionsTypeName;
				}
				if (pOptionsDict && PyBorrowedRef(pOptionsDict).IsDict())
				{
					if (self->SubType != sTypeCustom)
					{
						PyBorrowedRef	pKeyDict, pValueDict;
						Py_ssize_t pos = 0;
						std::map<std::string, std::string> mpOptions;
						while (PyDict_Next(pOptionsDict, &pos, &pKeyDict, &pValueDict))
						{
							std::string sOptionName = pKeyDict;
							std::string sOptionValue = pValueDict;
							mpOptions.insert(std::pair<std::string, std::string>(sOptionName, sOptionValue));
						}
						Py_BEGIN_ALLOW_THREADS
						m_sql.SetDeviceOptions(self->ID, mpOptions);
						Py_END_ALLOW_THREADS
					}
					else
					{
						std::string sOptionValue;
						PyBorrowedRef	pValue = PyDict_GetItemString(pOptionsDict, "Custom");
						if (pValue)
						{
							sOptionValue = PyUnicode_AsUTF8(pValue);
						}

						std::string sLastUpdate = TimeToString(nullptr, TF_DateTime);
						Py_BEGIN_ALLOW_THREADS
						m_sql.UpdateDeviceValue("Options", iUsed, sID);
						m_sql.safe_query("UPDATE DeviceStatus SET Options='%q', LastUpdate='%q' WHERE (ID==%s)",
							sOptionValue.c_str(), sLastUpdate.c_str(), sID.c_str());
						Py_END_ALLOW_THREADS
					}
				}
			}
			Py_DECREF(OptionsTypeName);

			// Grab state in db
			CUnitEx_refresh(self);

			if (bUpdateProperties) {
				// Then compare to object saved states and change only if different
				// Name change
				if (sName.compare(PyBorrowedRef(self->Name)) != 0)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("Name", sName, sID);
					Py_END_ALLOW_THREADS
				}

				// Description change
				if (sDescription.compare(PyBorrowedRef(self->Description)) != 0)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("Description", sDescription, sID);
					Py_END_ALLOW_THREADS
				}

				// Image change
				if (iImage != self->Image)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("CustomImage", iImage, sID);
					Py_END_ALLOW_THREADS
				}

				// BatteryLevel change
				if (iBatteryLevel != self->BatteryLevel)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("BatteryLevel", iBatteryLevel, sID);
					Py_END_ALLOW_THREADS
				}

				// SignalLevel change
				if (iSignalLevel != self->SignalLevel)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("SignalLevel", iSignalLevel, sID);
					Py_END_ALLOW_THREADS
				}

				// Used change
				if (iUsed != self->Used)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("Used", iUsed, sID);
					Py_END_ALLOW_THREADS
				}

				// Color change
				if (sColor.compare(PyBorrowedRef(self->Color)) != 0)
				{
					Py_BEGIN_ALLOW_THREADS
					m_sql.UpdateDeviceValue("Color", sColor, sID);
					Py_END_ALLOW_THREADS
				}

				// Adjustment and multiplier changes. Written with %.9g, which round-trips any float, not through
				// UpdateDeviceValue(), whose float overload rounds to two decimals
				const bool bAdjustment = (fAdjustment != fLoadedAdjustment);
				const bool bMultiplier = (fMultiplier != fLoadedMultiplier);
				const bool bAdjustment2 = (fAdjustment2 != fLoadedAdjustment2);
				const bool bMultiplier2 = (fMultiplier2 != fLoadedMultiplier2);
				if ((bAdjustment || bMultiplier || bAdjustment2 || bMultiplier2)
					&& NormalizeUnitAdjustments(pModState->pPlugin, self->Unit, fAdjustment, fMultiplier, fAdjustment2, fMultiplier2))
				{
					// What the database holds after the writes below, for the event system cache
					const float fCachedAdjustment = bAdjustment ? fAdjustment : self->Adjustment;
					const float fCachedMultiplier = bMultiplier ? fMultiplier : self->Multiplier;
					const float fCachedAdjustment2 = bAdjustment2 ? fAdjustment2 : self->Adjustment2;
					const float fCachedMultiplier2 = bMultiplier2 ? fMultiplier2 : self->Multiplier2;
					const uint64_t ulDevID = static_cast<uint64_t>(self->ID);
					Py_BEGIN_ALLOW_THREADS
					if (bAdjustment)
						m_sql.safe_query("UPDATE DeviceStatus SET AddjValue=%.9g WHERE (ID==%s)", fAdjustment, sID.c_str());
					if (bMultiplier)
						m_sql.safe_query("UPDATE DeviceStatus SET AddjMulti=%.9g WHERE (ID==%s)", fMultiplier, sID.c_str());
					if (bAdjustment2)
						m_sql.safe_query("UPDATE DeviceStatus SET AddjValue2=%.9g WHERE (ID==%s)", fAdjustment2, sID.c_str());
					if (bMultiplier2)
						m_sql.safe_query("UPDATE DeviceStatus SET AddjMulti2=%.9g WHERE (ID==%s)", fMultiplier2, sID.c_str());
					// The event system caches these fields (a counter's divider among them)
					m_mainworker.m_eventsystem.UpdateDeviceAdjustments(ulDevID, fCachedAdjustment, fCachedMultiplier, fCachedAdjustment2, fCachedMultiplier2);
					Py_END_ALLOW_THREADS
				}
			}

			// Type change
			if (iType != self->Type)
			{
				Py_BEGIN_ALLOW_THREADS
				m_sql.UpdateDeviceValue("Type", iType, sID);
				Py_END_ALLOW_THREADS
			}

			// SubType change
			if (iSubType != self->SubType)
			{
				Py_BEGIN_ALLOW_THREADS
				m_sql.UpdateDeviceValue("SubType", iSubType, sID);
				Py_END_ALLOW_THREADS
			}

			// SwitchType change
			if (iSwitchType != self->SwitchType)
			{
				Py_BEGIN_ALLOW_THREADS
				m_sql.UpdateDeviceValue("SwitchType", iSwitchType, sID);
				Py_END_ALLOW_THREADS
			}

			// Always consume pending_user to prevent leaking to later updates
			std::string effectiveUser = pModState->pPlugin->ConsumePendingUser();
			if (effectiveUser.empty())
				effectiveUser = pModState->pPlugin->m_Name;

			if (!bSuppressTriggers) {
				uint64_t DevRowIdx = -1;

				Py_BEGIN_ALLOW_THREADS
				std::string devname = sName.c_str();

				DevRowIdx = m_sql.UpdateValue(
					pModState->pPlugin->m_HwdID,
					0,
					sDeviceID.c_str(),
					self->Unit,
					iType,
					iSubType,
					iSignalLevel,
					iBatteryLevel,
					nValue,
					sValue.c_str(),
					devname,
					true,
					effectiveUser.c_str()
				);
				Py_END_ALLOW_THREADS

				if (DevRowIdx == (uint64_t)-1)
				{
					pModState->pPlugin->Log(LOG_ERROR, "Update to 'UnitEx' failed to update any DeviceStatus records for key %d/%s/%d", pModState->pPlugin->m_HwdID, sDeviceID.c_str(), self->Unit);
					Py_RETURN_NONE;
				}

				m_mainworker.sOnDeviceReceived(pModState->pPlugin->m_HwdID, self->ID, pModState->pPlugin->m_Name, NULL);
				m_mainworker.CheckSceneCode(DevRowIdx, (const unsigned char)self->Type, (const unsigned char)self->SubType, nValue, sValue.c_str(), "Python");

				// Only trigger notifications if a used value is changed
				if (self->Used)
				{
					// if this is an internal Security Panel then there are some extra updates required if state has changed
					if ((self->Type == pTypeSecurity1) && (self->SubType == sTypeDomoticzSecurity) && (self->nValue != nValue))
					{
						Py_BEGIN_ALLOW_THREADS
							switch (nValue)
							{
							case sStatusArmHome:
							case sStatusArmHomeDelayed:
								m_sql.UpdatePreferencesVar("SecStatus", SECSTATUS_ARMEDHOME);
								m_mainworker.UpdateDomoticzSecurityStatus(SECSTATUS_ARMEDHOME, "Python");
								break;
							case sStatusArmAway:
							case sStatusArmAwayDelayed:
								m_sql.UpdatePreferencesVar("SecStatus", SECSTATUS_ARMEDAWAY);
								m_mainworker.UpdateDomoticzSecurityStatus(SECSTATUS_ARMEDAWAY, "Python");
								break;
							case sStatusDisarm:
							case sStatusNormal:
							case sStatusNormalDelayed:
							case sStatusNormalTamper:
							case sStatusNormalDelayedTamper:
								m_sql.UpdatePreferencesVar("SecStatus", SECSTATUS_DISARMED);
								m_mainworker.UpdateDomoticzSecurityStatus(SECSTATUS_DISARMED, "Python");
								break;
							}
						Py_END_ALLOW_THREADS
					}

					// Notifications
					if (!IsLightOrSwitch(iType, iSubType))
					{
						m_notifications.CheckAndHandleNotification(DevRowIdx, pModState->pPlugin->m_HwdID, sDeviceID, sName, self->Unit, iType, iSubType, nValue, sValue);
					}
				}
			}

			PyNewRef	pRetVal = CUnitEx_refresh(self);
		}
		else
		{
			_log.Log(LOG_ERROR, "Device update failed, Device object is not associated with a plugin.");
		}

		Py_RETURN_NONE;
	}

	PyObject *CUnitEx_delete(CUnitEx *self)
	{
		module_state *pModState = CPlugin::FindModule();
		if (!pModState)
		{
			_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
			Py_RETURN_NONE;
		}

		if (pModState->pPlugin)
		{
			std::string sName = PyBorrowedRef(self->Name);
			if (self->ID != -1)
			{
				if (pModState->pPlugin->m_bDebug & PDM_DEVICE)
				{
					pModState->pPlugin->Debug(DEBUG_PYTHON, "(%s) Deleting unit '%s'.", pModState->pPlugin->m_Name.c_str(), sName.c_str());
				}

				// Make sure the entry to delete exists and is for the correct hardware
				std::vector<std::vector<std::string>> result;
				{
					PyAllowThreads gil;
					result = m_sql.safe_query("SELECT Name FROM DeviceStatus WHERE (HardwareID==%d) AND (ID==%d)", pModState->pPlugin->m_HwdID, self->ID);
					// Same path as deleting the device from the web UI, so its history,
					// notifications, timers, scene and plan rows go with it instead of
					// lingering for whichever device is handed this idx next.
					if (!result.empty())
						m_sql.DeleteDevices(std::to_string(self->ID));
				}
				if (result.empty())
				{
					pModState->pPlugin->Log(LOG_ERROR, "(%s) Unit deletion failed, Hardware %d does not have a Unit with ID %d in the database.",
								pModState->pPlugin->m_Name.c_str(), pModState->pPlugin->m_HwdID, self->ID);
				}
			}
			else
			{
				pModState->pPlugin->Log(LOG_ERROR, "(%s) Unit deletion failed, '%s' does not represent a device in Domoticz.", pModState->pPlugin->m_Name.c_str(), sName.c_str());
			}
		}
		else
		{
			_log.Log(LOG_ERROR, "Unit deletion failed, UnitEx object is not associated with a plugin.");
		}

		Py_RETURN_NONE;
	}

	PyObject *CUnitEx_touch(CUnitEx *self)
	{
		module_state *pModState = CPlugin::FindModule();
		if (!pModState)
		{
			_log.Log(LOG_ERROR, "(%s) Unable to obtain module state.", __func__);
			Py_RETURN_NONE;
		}

		if (!pModState->pPlugin)
		{
			_log.Log(LOG_ERROR, "(%s) illegal operation, Plugin has not started yet.", __func__);
			return 0;
		}

		Py_BEGIN_ALLOW_THREADS if ((pModState->pPlugin) && (self->ID != -1))
		{
			pModState->pPlugin->SetHeartbeatReceived();
			std::string sID = std::to_string(self->ID);
			m_sql.UpdateLastUpdate(sID);
		}
		else
		{
			pModState->pPlugin->Log(LOG_ERROR, "Unit touch failed, UnitEx object is not associated with a plugin.");
		}
		Py_END_ALLOW_THREADS
		
		return CUnitEx_refresh(self);
	}

	PyObject *CUnitEx_str(CUnitEx *self)
	{
		PyObject *pRetVal = PyUnicode_FromFormat("Unit: %d, Name: '%U', nValue: %d, sValue: '%U', LastUpdate: %U", self->Unit, self->Name, self->nValue, self->sValue, self->LastUpdate);
		return pRetVal;
	}

	bool CUnitEx::isInstance(PyObject *pObject)
	{
		if (pObject)
		{
			PyBorrowedRef brModule = CPlugin::FindPyModule("DomoticzEx");
			if (brModule)
			{
				module_state* pModState = ((struct module_state*)PyModule_GetState(brModule));
				if (pModState)
				{
					int isUnit = PyObject_IsInstance(pObject, (PyObject*)pModState->pUnitClass);
					if (isUnit == -1)
					{
						_log.Log(LOG_ERROR, "%s: Error determining type of Python object", __func__);
						if (PyErr_Occurred())
						{
							PyErr_Clear();
						}
					}
					else if (isUnit)
					{
						return true;
					}
				}
			}
		}

		return false;
	}
} // namespace Plugins
#endif
