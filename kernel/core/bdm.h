// Zeton kernel — bdm（Boot Debug Monitor）：開機完成後核心自己的主迴圈（class bdm，bdm.cpp），不會回來
#pragma once

[[noreturn]] void bdm_run(bool irqs_on); // irqs_on：中斷可用，沒事時可以睡
