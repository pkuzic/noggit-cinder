// This file is part of Noggit3, licensed under GNU General Public License (version 3).
#pragma once

enum class uid_fix_mode
{
  none,
  max_uid,
  max_uid_background, // startup check: the scan runs on a worker, see MapIndex::startMaxUIDScan
  fix_all_fail_on_model_loading_error,
  fix_all_fuckporting_edition
};
