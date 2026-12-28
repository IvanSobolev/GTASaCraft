// When GTA crashes: where (module + offset, and the call stack) into GtaCraft.log, and a small
// minidump (GtaCraft_crash.dmp next to the ASI) to look at (SkyCraft's CrashLog.cpp). Chains to
// whatever handler came before.
#pragma once

namespace gtacraft::CrashLog
{
	// At load, and again once the game is up (in case something replaced it meanwhile).
	void Install();
}
