Для сборки проекта требуется CMake 3.14 и компилятор с поддержкой C++17.

mkdir build
cd build
cmake ..
make

После сборки исполняемый файл media_scanner появится в папке build. Запустите его:

./media_scanner --dir ~ --interval 30 --port 1234

