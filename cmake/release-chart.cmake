# 出貨版的 kernel.scxml：從同一份圖拿掉 <invoke>（bdm 只有開發版有）。不另外維護一份
#   cmake -DIN=kernel.scxml -DOUT=… -P release-chart.cmake
file(READ ${IN} _s)
string(REGEX REPLACE "\n[ \t]*<invoke [^\n]*/>[^\n]*" "" _t "${_s}")
if(_t STREQUAL _s OR _t MATCHES "<invoke")
  message(FATAL_ERROR "${IN}: 拿不掉 <invoke>，要自己一行")
endif()
file(WRITE ${OUT} "${_t}")
