#pragma once
#include <Arduino.h>
#include <math.h>

// ==================== 本地科学计算器求值引擎（贴合晨光 82MS 规则） ====================
// 支持：+ - * / ^ 括号 () 隐式乘法(2pi / 2(3+4) / 3sin30)、小数、负号(-2^2=-4)、
//      sin/cos/tan(角度制 DEG)、sqrt、log(10)、ln、pi、ans，区分 Math ERROR 与 Syntax ERROR

class CalcParser {
public:
  const char* s;
  int         pos;
  int         depth;
  bool        syntaxErr;
  bool        mathErr;
  double      lastAns;

  static const int MAX_DEPTH = 32;

  struct DepthScope {
    int& d;
    bool ok;
    explicit DepthScope(int& ref) : d(ref), ok(++ref <= MAX_DEPTH) {}
    ~DepthScope() { d--; }
  };

  CalcParser(const char* str, double ans)
      : s(str), pos(0), depth(0), syntaxErr(false), mathErr(false), lastAns(ans) {}

  bool hasErr() const { return syntaxErr || mathErr; }

  void skipSpaces() {
    while (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n') pos++;
  }

  static double degSin(double deg) {
    if (isnan(deg) || isinf(deg)) return NAN;
    double r = fmod(deg, 360.0);
    if (r < 0.0) r += 360.0;
    if (r < 1e-12 || fabs(r - 180.0) < 1e-12 || fabs(r - 360.0) < 1e-12) return 0.0;
    if (fabs(r - 90.0) < 1e-12)  return 1.0;
    if (fabs(r - 270.0) < 1e-12) return -1.0;
    return sin(r * (3.14159265358979323846 / 180.0));
  }

  static double degCos(double deg) {
    if (isnan(deg) || isinf(deg)) return NAN;
    double r = fmod(deg, 360.0);
    if (r < 0.0) r += 360.0;
    if (r < 1e-12 || fabs(r - 360.0) < 1e-12) return 1.0;
    if (fabs(r - 90.0) < 1e-12 || fabs(r - 270.0) < 1e-12) return 0.0;
    if (fabs(r - 180.0) < 1e-12) return -1.0;
    return cos(r * (3.14159265358979323846 / 180.0));
  }

  // 判断当前位置是否可作为隐式乘法右因子（如 2(3+4)、2pi、3sin30、(1+2)(3+4)）
  bool startsImplicitFactor() {
    skipSpaces();
    char c = s[pos];
    if (c == '(') return true;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      // 无条件排除用作乘号的 'x' / 'X'（本引擎无 x 开头函数或常量）
      if (c == 'x' || c == 'X') return false;
      return true;
    }
    return false;
  }

  double parseExpression() {
    DepthScope ds(depth);
    if (!ds.ok) { syntaxErr = true; return 0.0; }
    double v = parseTerm();
    while (!hasErr()) {
      skipSpaces();
      if (s[pos] == '+') { pos++; v += parseTerm(); }
      else if (s[pos] == '-') { pos++; v -= parseTerm(); }
      else break;
    }
    return v;
  }

  double parseTerm() {
    double v = parseUnary();
    while (!hasErr()) {
      skipSpaces();
      if (s[pos] == '*' || s[pos] == 'x' || s[pos] == 'X') {
        pos++; v *= parseUnary();
      } else if (s[pos] == '/') {
        pos++;
        double d = parseUnary();
        if (!hasErr() && d == 0.0) { mathErr = true; return 0.0; }
        v /= d;
        if (!hasErr() && (isnan(v) || isinf(v))) { mathErr = true; return 0.0; }
      } else if (startsImplicitFactor()) {
        v *= parsePower();
      } else break;
    }
    return v;
  }

  // 一元正负号优先级低于乘方：确保 -2^2 = -(2^2) = -4，同时 (-2)^2 = 4、2^-3 = 0.125
  double parseUnary() {
    DepthScope ds(depth);
    if (!ds.ok) { syntaxErr = true; return 0.0; }
    skipSpaces();
    if (s[pos] == '+') { pos++; return parseUnary(); }
    if (s[pos] == '-') { pos++; return -parseUnary(); }
    return parsePower();
  }

  double parsePower() {
    double base = parsePrimary();
    skipSpaces();
    if (!hasErr() && s[pos] == '^') {
      pos++;
      double expv = parseUnary(); // 右结合且允许指数带负号，如 2^-3、2^3^2
      if (hasErr()) return 0.0;
      double res = pow(base, expv);
      if (isnan(res) || isinf(res)) { mathErr = true; return 0.0; }
      return res;
    }
    return base;
  }

  bool matchWord(const char* word) {
    int len = strlen(word);
    for (int i = 0; i < len; i++) {
      char c = s[pos + i];
      if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
      if (c != word[i]) return false;
    }
    pos += len;
    return true;
  }

  double parseArg() {
    DepthScope ds(depth);
    if (!ds.ok) { syntaxErr = true; return 0.0; }
    skipSpaces();
    if (s[pos] == '(') {
      pos++;
      double v = parseExpression();
      skipSpaces();
      if (s[pos] == ')') pos++;
      else syntaxErr = true;
      return v;
    }
    double v = parseUnary();
    while (!hasErr() && startsImplicitFactor()) {
      v *= parsePower();
    }
    return v;
  }

  double parsePrimary() {
    skipSpaces();
    if (s[pos] == '(') {
      pos++;
      double v = parseExpression();
      skipSpaces();
      if (s[pos] == ')') pos++;
      else syntaxErr = true;
      return v;
    }

    if (matchWord("sqrt")) {
      double v = parseArg();
      if (!hasErr() && v < 0.0) { mathErr = true; return 0.0; }
      return sqrt(v);
    }
    if (matchWord("sin")) {
      double r = degSin(parseArg());
      if (!hasErr() && (isnan(r) || isinf(r))) { mathErr = true; return 0.0; }
      return r;
    }
    if (matchWord("cos")) {
      double r = degCos(parseArg());
      if (!hasErr() && (isnan(r) || isinf(r))) { mathErr = true; return 0.0; }
      return r;
    }
    if (matchWord("tan")) {
      double a = parseArg();
      if (hasErr()) return 0.0;
      double c = degCos(a);
      if (isnan(c) || c == 0.0) { mathErr = true; return 0.0; }
      double r = degSin(a) / c;
      if (isnan(r) || isinf(r)) { mathErr = true; return 0.0; }
      return r;
    }
    if (matchWord("log")) {
      // 支持 log10(...) 函数写法，同时保留 log10 = 1. 与 log100 = 2.
      int savedPos = pos;
      if (s[pos] == '1' && s[pos + 1] == '0') {
        int look = pos + 2;
        while (s[look] == ' ' || s[look] == '\t' || s[look] == '\r' || s[look] == '\n') look++;
        if (s[look] == '(') {
          pos += 2;
        } else {
          pos = savedPos;
        }
      }
      double v = parseArg();
      if (!hasErr() && v <= 0.0) { mathErr = true; return 0.0; }
      return log10(v);
    }
    if (matchWord("ln")) {
      double v = parseArg();
      if (!hasErr() && v <= 0.0) { mathErr = true; return 0.0; }
      return log(v);
    }
    if (matchWord("pi"))  return 3.14159265358979323846;
    if (matchWord("ans")) return lastAns;

    // 显式按十进制扫描数字字面量，防止 strtod 将 0x5 / 0X10 误解析为十六进制
    if ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.') {
      int start = pos;
      int p = start;
      bool hasDigits = false;
      while (s[p] >= '0' && s[p] <= '9') { hasDigits = true; p++; }
      if (s[p] == '.') {
        p++;
        while (s[p] >= '0' && s[p] <= '9') { hasDigits = true; p++; }
      }
      if (!hasDigits) { syntaxErr = true; return 0.0; }
      if (s[p] == 'e' || s[p] == 'E') {
        p++;
        if (s[p] == '+' || s[p] == '-') p++;
        bool hasExpDigits = false;
        while (s[p] >= '0' && s[p] <= '9') { hasExpDigits = true; p++; }
        if (!hasExpDigits) { syntaxErr = true; return 0.0; }
      }
      int numLen = p - start;
      if (numLen <= 0 || numLen >= 48) { syntaxErr = true; return 0.0; }
      char numBuf[48];
      memcpy(numBuf, s + start, numLen);
      numBuf[numLen] = '\0';
      char* endPtr = nullptr;
      double v = strtod(numBuf, &endPtr);
      if (endPtr != numBuf + numLen) { syntaxErr = true; return 0.0; }
      if (isnan(v) || isinf(v)) { mathErr = true; return 0.0; }
      pos = p;
      return v;
    }

    syntaxErr = true;
    return 0.0;
  }
};

// ==================== 计算器状态管理（供串口/实体键盘/墨水屏统一调用） ====================
static String calcExpr   = "";
static String calcDisp   = "0.";
static double calcAns    = 0.0;

static String formatCalcNumber(double v) {
  if (isnan(v) || isinf(v)) return "Math ERROR";
  if (v == 0.0) return "0."; // 消除 -0. 并保留极小科学计数法数值
  char buf[32];
  snprintf(buf, sizeof(buf), "%.10g", v);
  String out(buf);
  if (out.indexOf('.') < 0 && out.indexOf('e') < 0 && out.indexOf('E') < 0) {
    out += ".";
  }
  return out;
}

static void calcClear() {
  calcExpr = "";
  calcDisp = "0.";
}

static void calcBackspace() {
  // 按 UTF-8 字符边界删除末尾，避免将 × ÷ π √ 等多字节符号删成半截乱码
  size_t len = calcExpr.length();
  if (len == 0) return;
  size_t cut = len - 1;
  while (cut > 0 && ((unsigned char)calcExpr[cut] & 0xC0) == 0x80) {
    cut--;
  }
  calcExpr.remove(cut);
}

static void calcAppendToken(const String& tok) {
  if (calcExpr.length() < 64) {
    calcExpr += tok;
  }
}

static String calcEvaluateExpr(const String& expr) {
  String clean = expr;
  clean.trim();
  if (clean.length() == 0) {
    calcDisp = "0.";
    return calcDisp;
  }
  clean.replace("×", "*");
  clean.replace("÷", "/");
  clean.replace("π", "pi");
  clean.replace("√", "sqrt");

  CalcParser p(clean.c_str(), calcAns);
  double val = p.parseExpression();
  p.skipSpaces();
  if (p.mathErr || (!p.syntaxErr && p.s[p.pos] == '\0' && (isnan(val) || isinf(val)))) {
    calcDisp = "Math ERROR";
    return calcDisp;
  }
  if (p.syntaxErr || p.s[p.pos] != '\0') {
    calcDisp = "Syntax ERROR";
    return calcDisp;
  }
  calcAns  = val;
  calcDisp = formatCalcNumber(val);
  return calcDisp;
}

static String calcEvaluateCurrent() {
  return calcEvaluateExpr(calcExpr);
}

static const String& calcGetExpr()   { return calcExpr; }
static const String& calcGetResult() { return calcDisp; }
