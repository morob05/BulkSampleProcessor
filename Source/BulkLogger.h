/*
  ==============================================================================
	BulkLogger.h
	Simple thread-safe file logger for out-of-debugger diagnostics.
	Usage: BULK_LOG ("message");
	Log file is written to C:\ProcessedAudioSamples\BulkSampleProcessor.log
	and also to a fallback next to the executable.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if JUCE_WINDOWS
 #include <windows.h>
 #include <dbghelp.h>
 #pragma comment (lib, "dbghelp.lib")
#endif

//==============================================================================
class BulkLogger
{
public:
	//==========================================================================
	static BulkLogger& getInstance()
	{
		static BulkLogger instance;
		return instance;
	}

	//==========================================================================
	void log (const String& message)
	{
		ScopedLock sl (lock);

		String line = "[" + Time::getCurrentTime().formatted ("%H:%M:%S") + "] "
					  + message + "\r\n";

		logFile.appendText (line, false, false);

		// Also mirror to JUCE debug output while inside the debugger
		DBG (message);
	}

	File getLogFilePath() const { return logFile; }

private:
	//==========================================================================
	BulkLogger()
	{
		// Prefer the default output root; fall back to next to the exe.
		File dir ("C:\\ProcessedAudioSamples");
		if (! dir.isDirectory())
			dir.createDirectory();

		if (! dir.isDirectory())
			dir = File::getSpecialLocation (File::currentExecutableFile)
					  .getParentDirectory();

		logFile = dir.getChildFile ("BulkSampleProcessor.log");

		// Write a session header
		String header;
		header << "\r\n"
			   << "====================================================\r\n"
			   << "  Bulk Sample Processor — session started\r\n"
			   << "  " << Time::getCurrentTime().toString (true, true, true, true) << "\r\n"
			   << "====================================================\r\n";
		logFile.appendText (header, false, false);

#if JUCE_WINDOWS
		// Install a process-wide crash handler so access violations on ANY
		// thread (including the audio thread) get written to the log before
		// the process dies.
		::SetUnhandledExceptionFilter (crashHandler);
#endif
	}

#if JUCE_WINDOWS
	static LONG WINAPI crashHandler (EXCEPTION_POINTERS* ep)
	{
		// Best-effort write — lock may not be safe here, use raw Win32.
		auto& inst = getInstance();

		DWORD  code = ep ? ep->ExceptionRecord->ExceptionCode : 0;
		void*  addr = ep ? ep->ExceptionRecord->ExceptionAddress : nullptr;

		char buf[512];
		::wsprintfA (buf,
			"[CRASH] Unhandled exception 0x%08X at address 0x%p\r\n",
			(unsigned) code, addr);

		// Write directly so we don't go through the CriticalSection
		HANDLE h = ::CreateFileW (inst.logFile.getFullPathName().toWideCharPointer(),
								  GENERIC_WRITE, FILE_SHARE_READ, nullptr,
								  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h != INVALID_HANDLE_VALUE)
		{
			::SetFilePointer (h, 0, nullptr, FILE_END);
			DWORD written = 0;
			::WriteFile (h, buf, (DWORD) ::strlen (buf), &written, nullptr);

			// Write a minidump next to the log
			File dumpFile = inst.logFile.getSiblingFile ("BulkSampleProcessor.dmp");
			HANDLE hDump = ::CreateFileW (dumpFile.getFullPathName().toWideCharPointer(),
										  GENERIC_WRITE, 0, nullptr,
										  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (hDump != INVALID_HANDLE_VALUE)
			{
				MINIDUMP_EXCEPTION_INFORMATION mei {};
				mei.ThreadId          = ::GetCurrentThreadId();
				mei.ExceptionPointers = ep;
				mei.ClientPointers    = FALSE;
				::MiniDumpWriteDump (::GetCurrentProcess(),
									 ::GetCurrentProcessId(),
									 hDump,
									 MiniDumpWithThreadInfo,
									 ep ? &mei : nullptr,
									 nullptr, nullptr);
				::CloseHandle (hDump);

				char dumpMsg[512];
				::wsprintfA (dumpMsg, "[CRASH] Minidump written to: BulkSampleProcessor.dmp\r\n");
				::WriteFile (h, dumpMsg, (DWORD) ::strlen (dumpMsg), &written, nullptr);
			}

			::CloseHandle (h);
		}

		return EXCEPTION_CONTINUE_SEARCH; // let Windows show/report the crash normally
	}
#endif

	CriticalSection lock;
	File            logFile;

	JUCE_DECLARE_NON_COPYABLE (BulkLogger)
};

//==============================================================================
/** Convenience macro. */
#if JUCE_DEBUG
  #define BULK_LOG(msg) BulkLogger::getInstance().log ( \
	  "[" + File(__FILE__).getFileNameWithoutExtension() + ":" + String(__LINE__) + "] " + (msg))
#else
  #define BULK_LOG(msg) BulkLogger::getInstance().log (msg)
#endif#endif
