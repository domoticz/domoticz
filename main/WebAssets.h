#pragma once

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <zlib.h>

#ifdef WIN32
#include <windows.h>
#include "dirent_windows.h"
#else
#include <dirent.h>
#endif

#include "Helper.h"
#include "Logger.h"

extern std::string szWWWFolder;
extern std::string szUserDataFolder;

static const size_t WEB_ASSET_MAX_SIZE = 8 * 1024 * 1024;

inline bool IsSafeWebAssetName(const std::string& szName)
{
	if (szName.empty() || (szName.size() > 128))
		return false;
	if (szName.front() == '.')
		return false;
	if (szName.find("..") != std::string::npos)
		return false;

	for (const char c : szName)
	{
		if ((c >= '0') && (c <= '9'))
			continue;
		if ((c >= 'a') && (c <= 'z'))
			continue;
		if ((c >= 'A') && (c <= 'Z'))
			continue;
		if ((c == '.') || (c == '-') || (c == '_'))
			continue;
		return false;
	}
	return true;
}

inline bool IsAllowedWebAssetType(const std::string& szName)
{
	std::string szLower = szName;
	stdlower(szLower);
	const std::vector<std::string> allowed = { ".css", ".woff2", ".woff", ".ttf", ".otf", ".eot" };
	for (const auto& ext : allowed)
	{
		if ((szLower.size() > ext.size()) &&
			(szLower.compare(szLower.size() - ext.size(), ext.size(), ext) == 0))
			return true;
	}
	return false;
}

inline bool WebAssetDirExists(const std::string& szPath)
{
	DIR* pDir = opendir(szPath.c_str());
	if (pDir == nullptr)
		return false;
	closedir(pDir);
	return true;
}

// Icon libraries and uploaded icons are the user's own, so they are kept below the user
// data folder and not among the files which Domoticz ships: the web root may be
// read-only, or replaced on an upgrade. The web server looks in these folders first for
// /assets/ and /images/ (see CWebServer::StartServer) and then in the web root, so an
// installation which already has such files in the web root is still served them.
inline std::string WebAssetFolder()
{
	return szUserDataFolder + "assets";
}

// Where they were kept before. Nothing is written here any more.
inline std::string LegacyWebAssetFolder()
{
	return szWWWFolder + "/assets";
}

// The folder which has szName: the user data one, unless it is only in the web root
inline std::string WebAssetFolderOf(const std::string& szName)
{
	if (!file_exist((WebAssetFolder() + "/" + szName).c_str()) && file_exist((LegacyWebAssetFolder() + "/" + szName).c_str()))
		return LegacyWebAssetFolder();
	return WebAssetFolder();
}

// Custom pages, which the user or a plugin puts there: also looked for in the web root
inline std::string CustomPageFolder()
{
	return szUserDataFolder + "templates";
}

inline std::string LegacyCustomPageFolder()
{
	return szWWWFolder + "/templates";
}

inline std::string CustomImageFolder()
{
	return szUserDataFolder + "customimages";
}

inline std::string LegacyCustomImageFolder()
{
	return szWWWFolder + "/images";
}

// The path of an image by its file name: a custom icon in the user data folder, or else the web root
inline std::string ImageFile(const std::string& szFileName)
{
	const std::string szCustom = CustomImageFolder() + "/" + szFileName;
	if (file_exist(szCustom.c_str()))
		return szCustom;
	return LegacyCustomImageFolder() + "/" + szFileName;
}

// The three files of a custom icon are written from the database when they are missing
inline bool CustomImageFileExists(const std::string& szFileName)
{
	return file_exist_not_empty((CustomImageFolder() + "/" + szFileName).c_str()) || file_exist_not_empty((LegacyCustomImageFolder() + "/" + szFileName).c_str());
}

inline void RemoveCustomImageFiles(const std::string& szBase)
{
	for (const std::string& szFolder : { CustomImageFolder(), LegacyCustomImageFolder() })
	{
		for (const char* szSuffix : { ".png", "48_On.png", "48_Off.png" })
			std::remove((szFolder + "/" + szBase + szSuffix).c_str());
	}
}

inline bool WriteCustomImageFile(const std::string& szFileName, const unsigned char* pData, const size_t iSize)
{
	mkdir_deep(CustomImageFolder().c_str(), 0755);
	std::ofstream file((CustomImageFolder() + "/" + szFileName).c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
	if (!file.is_open())
		return false;
	file.write(reinterpret_cast<const char*>(pData), static_cast<std::streamsize>(iSize));
	return file.good();
}

inline bool EnsureWebAssetFolder()
{
	const std::string szFolder = WebAssetFolder();
	if (WebAssetDirExists(szFolder))
		return true;
	mkdir_deep(szFolder.c_str(), 0755);
	return WebAssetDirExists(szFolder);
}

// Writes szContent to a temp file next to the final destination, without touching any
// existing file. Callers may stage several files this way and only commit them (see
// CommitWebAssetFile) once every one of them has staged successfully, so a failure part
// way through an install never leaves some files replaced and others left as they were.
inline bool StageWebAssetFile(const std::string& szName, const std::string& szContent, const char* szLogTag, std::string& szTmpFile)
{
	if (!EnsureWebAssetFolder())
	{
		_log.Log(LOG_ERROR, "%s: could not create assets folder %s", szLogTag, WebAssetFolder().c_str());
		return false;
	}

	const std::string szFile = WebAssetFolder() + "/" + szName;
	szTmpFile = szFile + "." + GenerateUUID() + ".tmp";

	std::ofstream outfile(szTmpFile.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
	if (!outfile.is_open())
	{
		_log.Log(LOG_ERROR, "%s: could not write %s", szLogTag, szTmpFile.c_str());
		return false;
	}
	outfile.write(szContent.data(), static_cast<std::streamsize>(szContent.size()));
	outfile.flush();
	if (!outfile.good())
	{
		outfile.close();
		_log.Log(LOG_ERROR, "%s: write failed for %s", szLogTag, szTmpFile.c_str());
		std::remove(szTmpFile.c_str());
		return false;
	}
	outfile.close();
	if (!outfile.good())
	{
		_log.Log(LOG_ERROR, "%s: close failed for %s", szLogTag, szTmpFile.c_str());
		std::remove(szTmpFile.c_str());
		return false;
	}
	return true;
}

inline bool CommitWebAssetFile(const std::string& szName, const std::string& szTmpFile, const char* szLogTag)
{
	const std::string szFile = WebAssetFolder() + "/" + szName;
#ifdef WIN32
	bool bRenameOk = (MoveFileExA(szTmpFile.c_str(), szFile.c_str(), MOVEFILE_REPLACE_EXISTING) != 0);
#else
	bool bRenameOk = (std::rename(szTmpFile.c_str(), szFile.c_str()) == 0);
#endif
	if (!bRenameOk)
	{
		_log.Log(LOG_ERROR, "%s: could not replace %s", szLogTag, szFile.c_str());
		std::remove(szTmpFile.c_str());
		return false;
	}
	return true;
}

// Moves any existing szName out of the way into szBackupFile before it gets overwritten,
// so a failure further along a multi-file commit can put it back with RestoreWebAssetFile.
// szBackupFile is left empty when there was nothing to preserve.
inline bool BackupWebAssetFile(const std::string& szName, std::string& szBackupFile, const char* szLogTag)
{
	szBackupFile.clear();
	const std::string szFile = WebAssetFolder() + "/" + szName;
	if (!file_exist(szFile.c_str()))
		return true;

	szBackupFile = szFile + "." + GenerateUUID() + ".bak";
#ifdef WIN32
	bool bRenameOk = (MoveFileExA(szFile.c_str(), szBackupFile.c_str(), MOVEFILE_REPLACE_EXISTING) != 0);
#else
	bool bRenameOk = (std::rename(szFile.c_str(), szBackupFile.c_str()) == 0);
#endif
	if (!bRenameOk)
	{
		_log.Log(LOG_ERROR, "%s: could not back up %s before replacing it", szLogTag, szFile.c_str());
		szBackupFile.clear();
		return false;
	}
	return true;
}

// Undoes a commit: puts back the backup made by BackupWebAssetFile (or, if there was
// none, removes whatever CommitWebAssetFile put in that name's place) so a partially
// failed multi-file commit does not leave a library on a mix of old and new files.
// Returns false when the undo itself failed, which leaves the name holding the new
// file, nothing at all, or only the backup: the caller has to report that, because it
// is a worse state than the failure that triggered the rollback.
inline bool RestoreWebAssetFile(const std::string& szName, const std::string& szBackupFile)
{
	const std::string szFile = WebAssetFolder() + "/" + szName;
	if (szBackupFile.empty())
	{
		// There was nothing here before, so undoing the commit means removing what it
		// wrote; the name already being gone is the state we wanted either way.
		return ((std::remove(szFile.c_str()) == 0) || !file_exist(szFile.c_str()));
	}
#ifdef WIN32
	return (MoveFileExA(szBackupFile.c_str(), szFile.c_str(), MOVEFILE_REPLACE_EXISTING) != 0);
#else
	return (std::rename(szBackupFile.c_str(), szFile.c_str()) == 0);
#endif
}

inline void DiscardWebAssetBackup(const std::string& szBackupFile)
{
	if (!szBackupFile.empty())
		std::remove(szBackupFile.c_str());
}

inline void DiscardStagedWebAssetFile(const std::string& szTmpFile)
{
	if (!szTmpFile.empty())
		std::remove(szTmpFile.c_str());
}

inline bool WriteWebAssetFile(const std::string& szName, const std::string& szContent, const char* szLogTag)
{
	std::string szTmpFile;
	if (!StageWebAssetFile(szName, szContent, szLogTag, szTmpFile))
		return false;
	return CommitWebAssetFile(szName, szTmpFile, szLogTag);
}

inline bool IsWebAssetStylesheet(const std::string& szName)
{
	std::string szLower = szName;
	stdlower(szLower);
	return ((szLower.size() > 4) && (szLower.compare(szLower.size() - 4, 4, ".css") == 0));
}

inline std::string WebAssetGzipPath(const std::string& szName)
{
	return WebAssetFolder() + "/" + szName + ".gz";
}

inline void RemoveWebAssetGzip(const std::string& szName)
{
	std::error_code ec;
	std::filesystem::remove(WebAssetGzipPath(szName), ec);
	std::filesystem::remove(LegacyWebAssetFolder() + "/" + szName + ".gz", ec);
}

// The web server serves <name>.gz in place of a stylesheet when it exists, and
// otherwise compresses the file on every request. Icon libraries run to megabytes,
// so without this each page load spends seconds recompressing them.
inline bool WebAssetGzipIsCurrent(const std::string& szName)
{
	std::error_code ec;
	const std::filesystem::path src = WebAssetFolderOf(szName) + "/" + szName;
	std::filesystem::path gz = WebAssetGzipPath(szName);
	// One in the web root has its .gz beside it, when that is where it was written
	if (!std::filesystem::exists(gz, ec) && (src.parent_path() == std::filesystem::path(LegacyWebAssetFolder())))
		gz = LegacyWebAssetFolder() + "/" + szName + ".gz";
	if (!std::filesystem::exists(gz, ec))
		return false;
	const auto srcTime = std::filesystem::last_write_time(src, ec);
	if (ec)
		return false;
	const auto gzTime = std::filesystem::last_write_time(gz, ec);
	if (ec)
		return false;
	return gzTime >= srcTime;
}

inline bool WriteWebAssetGzip(const std::string& szName, const char* szLogTag)
{
	if (!IsWebAssetStylesheet(szName))
		return true;

	// The .gz of a stylesheet which is still in the web root is written to the user
	// data folder like any other, and the web server serves it from there.
	if (!EnsureWebAssetFolder())
		return false;
	const std::string szFile = WebAssetFolderOf(szName) + "/" + szName;
	std::ifstream infile(szFile.c_str(), std::ios::in | std::ios::binary);
	if (!infile.is_open())
		return false;
	std::string szContent((std::istreambuf_iterator<char>(infile)), std::istreambuf_iterator<char>());
	infile.close();

	const std::string szGzFile = WebAssetGzipPath(szName);
	const std::string szTmpFile = szGzFile + "." + GenerateUUID() + ".tmp";
	gzFile gz = gzopen(szTmpFile.c_str(), "wb9");
	if (gz == nullptr)
	{
		_log.Log(LOG_ERROR, "%s: could not create %s", szLogTag, szTmpFile.c_str());
		return false;
	}
	bool bOK = true;
	size_t iPos = 0;
	while (bOK && (iPos < szContent.size()))
	{
		const unsigned int iChunk = static_cast<unsigned int>(std::min<size_t>(szContent.size() - iPos, 1024 * 1024));
		if (gzwrite(gz, szContent.data() + iPos, iChunk) != static_cast<int>(iChunk))
			bOK = false;
		iPos += iChunk;
	}
	if (gzclose(gz) != Z_OK)
		bOK = false;
	if (!bOK)
	{
		_log.Log(LOG_ERROR, "%s: could not compress %s", szLogTag, szFile.c_str());
		std::remove(szTmpFile.c_str());
		return false;
	}
	if (!CommitWebAssetFile(szName + ".gz", szTmpFile, szLogTag))
		return false;
	return true;
}

inline bool WebAssetFileExists(const std::string& szName)
{
	return file_exist((WebAssetFolder() + "/" + szName).c_str()) || file_exist((LegacyWebAssetFolder() + "/" + szName).c_str());
}

// From the web root as well, or the one there would be served in its place. That one goes
// first, with its .gz: when it cannot be removed, the one in the user data folder is kept.
inline bool RemoveWebAssetFile(const std::string& szName)
{
	for (const char* szSuffix : { "", ".gz" })
	{
		const std::string szLegacy = LegacyWebAssetFolder() + "/" + szName + szSuffix;
		std::remove(szLegacy.c_str());
		if (file_exist(szLegacy.c_str()))
			return false;
	}
	RemoveWebAssetGzip(szName);
	std::remove((WebAssetFolder() + "/" + szName).c_str());
	return !WebAssetFileExists(szName);
}
