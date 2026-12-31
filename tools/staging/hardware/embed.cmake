# Writes the bytes of a program as a list for C++. cmake -DINPUT=<file> -DOUTPUT=<file> -P embed.cmake
file(READ "${INPUT}" bytes HEX)
string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
file(WRITE "${OUTPUT}" "${bytes}\n")
