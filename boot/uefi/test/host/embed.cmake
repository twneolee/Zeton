# cmake -DIN=loader.scxml -DOUT=loader_scxml.inc -P embed.cmake（和 boot/uefi/CMakeLists.txt 產生的一樣）
file(READ ${IN} _hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hex "${_hex}")
if(NOT DEFINED VAR)
  set(VAR kEmbeddedLoaderScxml)
endif()
file(WRITE ${OUT} "static const unsigned char ${VAR}[] = {${_hex}0x00};\n")
