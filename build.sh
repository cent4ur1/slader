cmake --preset dev
cmake --build --preset dev
clear
echo "running cheat"
sleep 2
./build/sladar
