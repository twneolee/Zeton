// z-echo — 給別人用 <invoke> 叫起來的測試服務
#include <zeton/service.h>

ZT_CHART("z-echo.scxml")

class echo {
  public:
    ZT_ENTER(echo, crash) { volatile uintptr_t nowhere = 0; *reinterpret_cast<volatile int*>(nowhere) = 1; }
};
int main() { return zt::run<echo>(); }
