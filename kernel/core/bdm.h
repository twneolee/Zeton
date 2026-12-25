// Zeton kernel — bdm（Boot Debug Monitor，class bdm，bdm.cpp）：開機每一步之間看一次有沒有主機命令
#pragma once

#ifdef ZETON_RELEASE
inline void bdm_look() {}
#else
void bdm_look();
#endif
