#include "archive.h"

#ifdef _WIN32
#include <minizip/zip.h>
#include <minizip/unzip.h>
#else
#include <zip.h>
#include <unzip.h>
#endif

void Zip::GetModificationTime(const char* path, void* zfi)
{
	zip_fileinfo* zi = (zip_fileinfo*)zfi;
	struct stat st = { 0 };
	memset(zi, 0, sizeof(zip_fileinfo));
	if (0 == stat(path, &st)) {
#ifdef _WIN32
		struct tm tm = { 0 };
		localtime_s(&tm, &st.st_mtime);
		zi->tmz_date.tm_sec = tm.tm_sec;
		zi->tmz_date.tm_min = tm.tm_min;
		zi->tmz_date.tm_hour = tm.tm_hour;
		zi->tmz_date.tm_mday = tm.tm_mday;
		zi->tmz_date.tm_mon = tm.tm_mon;
		zi->tmz_date.tm_year = tm.tm_year + 1900;
#else
		struct tm* tm = localtime(&st.st_mtime);
		zi->tmz_date.tm_sec = tm->tm_sec;
		zi->tmz_date.tm_min = tm->tm_min;
		zi->tmz_date.tm_hour = tm->tm_hour;
		zi->tmz_date.tm_mday = tm->tm_mday;
		zi->tmz_date.tm_mon = tm->tm_mon;
		zi->tmz_date.tm_year = tm->tm_year + 1900;
#endif
	}
}

bool Zip::_WriteFileToZip(void* hZip, const string& strFile, const string& strRelativePath, int zip_level)
{
	FILE* fp = NULL;
	_fopen64(fp, strFile.c_str(), "rb");
	if (NULL == fp) {
		ZLog::ErrorV(">>> Zip: Failed to open file: %s\n", strFile.c_str());
		return false;
	}

	// Enable buffered read for better performance
	setvbuf(fp, NULL, _IOFBF, 64 * 1024);

	zip_fileinfo zi = { 0 };
	GetModificationTime(strFile.c_str(), &zi);
	if (ZIP_OK != zipOpenNewFileInZip3_64(hZip, strRelativePath.c_str(), &zi, NULL, 0, NULL, 0, NULL, Z_DEFLATED, zip_level, 0, -MAX_WBITS, DEF_MEM_LEVEL, 0, NULL, 0, 0)) {
		fclose(fp);
		ZLog::ErrorV(">>> Zip: Failed to add file to zip: %s\n", strRelativePath.c_str());
		return false;
	}

	bool bRet = true;
	// Increased buffer size from 4KB to 1MB for better compression performance
	uint32_t uBufSize = 1024 * 1024;
	char* buffer = (char*)malloc(uBufSize);
	if (NULL != buffer) {
		size_t bytes_read = fread(buffer, 1, uBufSize, fp);
		while (bytes_read > 0) {
			if (zipWriteInFileInZip(hZip, buffer, (uint32_t)bytes_read) < 0) {
				bRet = false;
				break;
			}
			bytes_read = fread(buffer, 1, uBufSize, fp);
		}
		free(buffer);
	} else {
		// Fallback to smaller buffer if allocation fails
		char smallBuffer[4096];
		size_t bytes_read = fread(smallBuffer, 1, sizeof(smallBuffer), fp);
		while (bytes_read > 0) {
			if (zipWriteInFileInZip(hZip, smallBuffer, (uint32_t)bytes_read) < 0) {
				bRet = false;
				break;
			}
			bytes_read = fread(smallBuffer, 1, sizeof(smallBuffer), fp);
		}
	}

	zipCloseFileInZip(hZip);
	fclose(fp);
	return bRet;
}

bool Zip::_CreateFolderToZip(void* hZip, const string& strFolder, const string& strRelativePath, int zip_level)
{
	zip_fileinfo zi = { 0 };
	GetModificationTime(strFolder.c_str(), &zi);
	if (ZIP_OK != zipOpenNewFileInZip3_64(hZip, strRelativePath.c_str(), &zi, NULL, 0, NULL, 0, NULL, Z_DEFLATED, zip_level, 0, -MAX_WBITS, DEF_MEM_LEVEL, 0, NULL, 0, 0)) {
		ZLog::ErrorV(">>> Zip: Failed to create folder to zip: %s\n", strRelativePath.c_str());
		return false;
	}
	zipCloseFileInZip(hZip);
	return true;
}

bool Zip::Archive(const string& strFolder, const string& strZipFile, int nZipLevel)
{
	 if (nZipLevel < 0 || nZipLevel > 9) {
		ZLog::ErrorV(">>> Zip: Invalid compression level: %d\n", nZipLevel);
        return false;
    }
    
    zipFile zf = zipOpen64(strZipFile.c_str(), 0);
    if (!zf) {
		ZLog::ErrorV(">>> Zip: Failed to create zip file: %s\n", strZipFile.c_str());
        return false;
    }

	bool bRet = true;
	ZFile::EnumFolder(strFolder.c_str(), true, NULL, [&](bool bFolder, const string& strPath) {
		string strRelativePath = strPath.substr(strFolder.size() + 1);
		ZUtil::StringReplace(strRelativePath, "\\", "/");

#ifdef _WIN32
		iconv ic;
		strRelativePath = ic.A2U8(strRelativePath);
#endif

		if (bFolder) {
			strRelativePath += "/";
			if (!_CreateFolderToZip(zf, strPath, strRelativePath, nZipLevel)) {
				bRet = false;
				return true;
			}
		} else {
			if (!_WriteFileToZip(zf, strPath, strRelativePath, nZipLevel)) {
				bRet = false;
				return true;
			}
		}
		return false;
	});

    zipClose(zf, NULL);
	return bRet;
}

bool Zip::_EnumZipItems(const char* zip_file, enum_zip_items_callback callback)
{
	unzFile uf = unzOpen64(zip_file);
	if (NULL == uf) {
		return false;
	}

	unz_global_info64 gi;
	if (UNZ_OK != unzGetGlobalInfo64(uf, &gi)) {
		unzClose(uf);
		return false;
	}

	bool bRet = true;
	unz_file_info64 fi = { 0 };
	char szPath[PATH_MAX * 2] = { 0 };  // Increased buffer for UTF-8
	char szExtra[PATH_MAX] = { 0 };     // Buffer for extra field (may contain UTF-8 filename)
	for (int i = 0; i < gi.number_entry; i++) {
		// Read file info with extra field to get UTF-8 filename if available
		if (UNZ_OK != unzGetCurrentFileInfo64(uf, &fi, szPath, PATH_MAX * 2, szExtra, PATH_MAX, NULL, 0)) {
			bRet = false;
			break;
		}

		string strPath = szPath;
		ZUtil::StringTrim(strPath);

		// Try to extract UTF-8 filename from extra field if available
		// ZIP format uses Info-ZIP Unicode Path Extra Field (0x7075) for UTF-8 filenames
		// This is a workaround for minizip's limited UTF-8 support
		// For full UTF-8 support, consider upgrading to minizip-ng or libzip
		if (fi.size_file_extra > 0 && szExtra != NULL) {
			uint8_t* pExtra = (uint8_t*)szExtra;
			uint32_t uExtraPos = 0;
			while (uExtraPos + 4 <= fi.size_file_extra) {
				// Read header ID (2 bytes, little-endian)
				uint16_t uHeaderId = pExtra[uExtraPos] | (pExtra[uExtraPos + 1] << 8);
				// Read data size (2 bytes, little-endian)
				uint16_t uDataSize = pExtra[uExtraPos + 2] | (pExtra[uExtraPos + 3] << 8);
				
				// Info-ZIP Unicode Path Extra Field: 0x7075
				if (uHeaderId == 0x7075 && uDataSize > 5 && (uExtraPos + 4 + uDataSize) <= fi.size_file_extra) {
					uint8_t* pData = pExtra + uExtraPos + 4;
					// Skip version (1 byte) and CRC32 (4 bytes), then read UTF-8 filename
					uint32_t uUtf8Len = uDataSize - 5;
					if (uUtf8Len > 0 && uUtf8Len < PATH_MAX * 2) {
						char szUtf8Path[PATH_MAX * 2] = { 0 };
						memcpy(szUtf8Path, pData + 5, uUtf8Len);
						// Remove null terminator if present
						if (uUtf8Len > 0 && szUtf8Path[uUtf8Len - 1] == 0) {
							uUtf8Len--;
						}
						if (uUtf8Len > 0 && szUtf8Path[0] != 0) {
							strPath = string(szUtf8Path, uUtf8Len);
							break;  // Found UTF-8 filename, use it
						}
					}
				}
				uExtraPos += 4 + uDataSize;
				if (uExtraPos >= fi.size_file_extra) break;
			}
		}

#ifdef _WIN32
		iconv ic;
		strPath = ic.U82A(strPath);
#endif

		bool bFolder = false;
		if (('/' == strPath.back())) {
			bFolder = true;
			strPath.pop_back();
		}

		if (NULL != callback) {
			if (!callback(uf, bFolder, strPath)) {
				bRet = false;
				break;
			}
		}

		if (i < gi.number_entry - 1) {
			if (UNZ_OK != unzGoToNextFile(uf)) {
				bRet = false;
				break;
			}
		}
	}

	unzClose(uf);
	return bRet;
}

bool Zip::_ReadFileFromZip(void* hZip, const string& strPath, const string& strRootFolder)
{
	string strFile = strRootFolder + "/" + strPath;
	string strFolder = strFile;
	ZFile::PathRemoveFileSpec(strFolder);
	if (!ZFile::CreateFolder(strFolder.c_str())) {
		return false;
	}

	if (UNZ_OK != unzOpenCurrentFile(hZip)) {
		return false;
	}

	FILE* fp = NULL;
	_fopen64(fp, strFile.c_str(), "wb");
	if (NULL == fp) {
		unzCloseCurrentFile(hZip);
		return false;
	}

	bool bRet = true;
	// Increased buffer size from 512KB to 4MB for better performance
	uint32_t uBufSize = 4 * 1024 * 1024;
	char* pbuff = (char*)malloc(uBufSize);
	if (NULL != pbuff) {
		// Enable buffered write for better performance
		setvbuf(fp, NULL, _IOFBF, 64 * 1024);
		
		int32_t nReaded = unzReadCurrentFile(hZip, pbuff, uBufSize);
		while (nReaded > 0) {
			if (nReaded != fwrite(pbuff, 1, nReaded, fp)) {
				bRet = false;
				break;
			}
			nReaded = unzReadCurrentFile(hZip, pbuff, uBufSize);
		}
		free(pbuff);
	} else {
		bRet = false;
	}

	fclose(fp);
	unzCloseCurrentFile(hZip);
	return bRet;
}

bool Zip::_Extract(const char* zip_file, const char* output_folder)
{
	return _EnumZipItems(zip_file, [&](unzFile uFile, bool bFolder, const string& strPath) {
		if (bFolder) {
			if (!ZFile::CreateFolderV("%s/%s", output_folder, strPath.c_str())) {
				return false;
			}
		} else {
			if (!_ReadFileFromZip(uFile, strPath, output_folder)) {
				return false;
			}
		}
		return true;
	});
}

bool Zip::_ExtractUsingSystemUnzip(const char* zip_file, const char* output_folder)
{
#ifndef _WIN32
	// Try to use system unzip command for better performance on macOS/Linux
	// System unzip is faster and more reliable for large files
	string strCmd = "command -v unzip > /dev/null 2>&1";
	if (0 == system(strCmd.c_str())) {
		ZLog::PrintV(">>> Using system unzip for extraction...\n");
		
		// Create output folder
		if (!ZFile::CreateFolder(output_folder)) {
			return false;
		}
		
		// Use unzip with UTF-8 support via environment variable
		// Set UNZIP environment variable to use UTF-8 encoding
		// This works better than -O option which may not be supported
		string strUnzipCmd = "UNZIP=\"-O UTF-8\" unzip -q -o \"";
		strUnzipCmd += zip_file;
		strUnzipCmd += "\" -d \"";
		strUnzipCmd += output_folder;
		strUnzipCmd += "\" 2>&1";
		
		int ret = system(strUnzipCmd.c_str());
		if (0 == ret) {
			return true;
		}
		
		// Fallback: try with -U option (Unicode escapes) for better UTF-8 support
		ZLog::PrintV(">>> Trying unzip with Unicode support (-U option)...\n");
		strUnzipCmd = "unzip -q -o -U \"";
		strUnzipCmd += zip_file;
		strUnzipCmd += "\" -d \"";
		strUnzipCmd += output_folder;
		strUnzipCmd += "\" 2>&1";
		
		ret = system(strUnzipCmd.c_str());
		if (0 == ret) {
			return true;
		}
		
		// Final fallback: try without any special options
		ZLog::PrintV(">>> Trying unzip without special options...\n");
		strUnzipCmd = "unzip -q -o \"";
		strUnzipCmd += zip_file;
		strUnzipCmd += "\" -d \"";
		strUnzipCmd += output_folder;
		strUnzipCmd += "\" 2>&1";
		
		ret = system(strUnzipCmd.c_str());
		if (0 == ret) {
			return true;
		} else {
			ZLog::WarnV(">>> System unzip failed (code: %d), falling back to internal minizip...\n", ret);
		}
	}
#endif
	return false;
}

bool Zip::Extract(const char* zip_file, const char* output_folder)
{
	ZFile::RemoveFolder(output_folder);
	
	// For large files (> 500MB), use system unzip for better performance and reliability
	// minizip may have issues with very large files
	int64_t fileSize = ZFile::GetFileSize(zip_file);
	const int64_t LARGE_FILE_THRESHOLD = 500 * 1024 * 1024; // 500MB
	
	if (fileSize > LARGE_FILE_THRESHOLD) {
		ZLog::PrintV(">>> Large file detected (%s), using system unzip for better performance...\n", ZFile::GetFileSizeString(zip_file).c_str());
		// Try system unzip first for large files
		if (_ExtractUsingSystemUnzip(zip_file, output_folder)) {
			return true;
		}
		ZLog::Warn(">>> System unzip failed for large file, falling back to minizip...\n");
	}
	
	// Use internal minizip implementation with UTF-8 support
	// This works better for smaller files and has UTF-8 support
	if (!_Extract(zip_file, output_folder)) {
		ZFile::RemoveFolder(output_folder);
		return false;
	}
	return true;
}
