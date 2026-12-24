#include "cart.h"

#include "loader.h"
#include "stegano.h"
#include "vm/machine.h"
#include "vm/lua_bridge.h"

#include <cstdio>
#include <cstring>
#include <memory>

using namespace retro8;

std::string io::cartDirectory;

bool io::readFile(const std::string& path, std::vector<uint8_t>& out)
{
  FILE* file = std::fopen(path.c_str(), "rb");
  if (!file)
    return false;

  out.clear();
  uint8_t buffer[16384];
  size_t count;
  while ((count = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
    out.insert(out.end(), buffer, buffer + count);
  std::fclose(file);
  return true;
}

std::string io::findCart(const std::string& name)
{
  if (name.empty() || name[0] == '#')
    return std::string();

  const std::string base = name[0] == '/' || cartDirectory.empty() ? name : cartDirectory + "/" + name;
  for (const char* suffix : { "", ".p8", ".p8.png" })
  {
    const std::string path = base + suffix;
    if (FILE* file = std::fopen(path.c_str(), "rb"))
    {
      std::fclose(file);
      return path;
    }
  }

  return std::string();
}

bool io::loadCart(const uint8_t* data, size_t size, Machine& m, bool dataOnly)
{
  if (size > 4 && std::memcmp(data, "\x89PNG", 4) == 0)
  {
    std::vector<uint8_t> out;
    unsigned long width, height;
    if (Platform::loadPNG(out, width, height, data, size, true) != 0)
      return false;

    std::vector<uint32_t> pixels(out.size() / 4);
    for (size_t i = 0; i < pixels.size(); ++i)
      pixels[i] = out[4 * i] | (out[4 * i + 1] << 8) | (out[4 * i + 2] << 16) | (out[4 * i + 3] << 24);

    PngData png = { pixels.data(), nullptr, pixels.size() };
    Stegano stegano;
    return dataOnly ? stegano.loadRom(png, m) : stegano.load(png, m);
  }

  Loader loader;
  loader.dataOnly = dataOnly;
  return loader.loadRaw(std::string(reinterpret_cast<const char*>(data), size), m);
}

bool io::cartRom(const std::string& name, uint8_t* rom)
{
  /* level carts read their data a cart at a time, so the last one read is kept */
  static std::string cachedPath;
  static std::vector<uint8_t> cached;

  const std::string path = findCart(name);
  if (path.empty())
    return false;

  if (path != cachedPath)
  {
    std::vector<uint8_t> data;
    if (!readFile(path, data))
      return false;

    std::unique_ptr<Machine> temporary(new Machine());
    if (!loadCart(data.data(), data.size(), *temporary, true))
      return false;

    cached.assign(temporary->memory().base(), temporary->memory().base() + address::CART_DATA_LENGTH);
    cachedPath = path;
  }

  std::memcpy(rom, cached.data(), address::CART_DATA_LENGTH);
  return true;
}

namespace
{
  struct Running
  {
    std::string path;
    std::string param;
    std::string breadcrumb;
    std::vector<uint8_t> image;
  };

  Running first, current;
  std::vector<Running> previous;

  bool start(Machine*& m, const Running& cart)
  {
    lua::cartdataFlush();
    lua::request = lua::Request::NONE;

    const std::string directory = io::cartDirectory, param = lua::cartParam, breadcrumb = lua::cartBreadcrumb;
    const size_t slash = cart.path.find_last_of('/');
    if (slash != std::string::npos)
      io::cartDirectory = cart.path.substr(0, slash);
    lua::cartParam = cart.param;
    lua::cartBreadcrumb = cart.breadcrumb;

    Machine* old = m;
    m = machine = new Machine();
    m->code().loadAPI();

    if (!io::loadCart(cart.image.data(), cart.image.size(), *m))
    {
      delete m;
      m = machine = old;
      io::cartDirectory = directory;
      lua::cartParam = param;
      lua::cartBreadcrumb = breadcrumb;
      return false;
    }

    delete old;

    if (m->code().hasInit())
      m->code().init();
    return true;
  }
}

bool io::startCart(Machine*& m, const std::string& path, const uint8_t* data, size_t size)
{
  first = Running();
  first.path = path;
  first.image.assign(data, data + size);
  cartDirectory.clear();
  return resetCart(m);
}

bool io::resetCart(Machine*& m)
{
  if (!start(m, first))
    return false;
  current = first;
  previous.clear();
  return true;
}

bool io::switchCart(Machine*& m)
{
  const lua::Request request = lua::request;
  lua::request = lua::Request::NONE;

  switch (request)
  {
  case lua::Request::LOAD:
  {
    Running next;
    next.path = lua::pendingCart;
    next.param = lua::pendingParam;
    next.breadcrumb = lua::pendingBreadcrumb;
    if (!readFile(next.path, next.image) || !start(m, next))
      return false;
    if (previous.size() < 16)
      previous.push_back(std::move(current));
    current = std::move(next);
    return true;
  }
  case lua::Request::RESET:
  {
    Running again = current;
    again.param = lua::pendingParam;
    if (!start(m, again))
      return false;
    current = std::move(again);
    return true;
  }
  case lua::Request::BACK:
  {
    if (previous.empty())
      return false;
    Running back = previous.back();
    if (!start(m, back))
      return false;
    previous.pop_back();
    current = std::move(back);
    return true;
  }
  default:
    return false;
  }
}
