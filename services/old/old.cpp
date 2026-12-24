// z-old — 測試用：介面版本不合的服務（版本在 CMakeLists.txt 給），永遠不該跑起來
#include <zeton/service.h>
ZT_CHART("z-old.scxml")
class old {
  public:
    ZT_ENTER(old, wrong) { zt::log("THIS MUST NEVER RUN"); }
};
int main() { return zt::run<old>(); }
