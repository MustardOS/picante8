#include "common.h"

#include "vm/machine.h"

#include <vector>
#include <string>
#include <sstream>

namespace retro8
{
  namespace io
  {
    class Loader
    {
    private:
      int valueForHexDigit(char c);
      void readBytes(const std::string& line, size_t from, uint8_t* dest, size_t count, bool lowFirst = false);

      template<typename T> std::vector<std::string> loadLines(T& stream);
      bool load(const std::vector<std::string>& lines, Machine& dest);
      void include(std::string name, std::stringstream& code, int depth);

    public:
      /* skip the code, for reading another cart's data */
      bool dataOnly = false;

      bool loadRaw(const std::string& data, Machine& dest);
      void loadFile(const std::string& path, Machine& dest);

      static bool isPngCartridge(const std::string& path);

      static void fixLine(std::string& line);

      
    };
  }
}