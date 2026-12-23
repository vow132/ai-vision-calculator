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
  bool        syntaxErr;
  bool        mathErr;
  double      lastAns;

  CalcParser(const char* str, double ans)
      : s(str), pos(0), syntaxErr(false), mathErr(false), lastAns(ans) {}

  bool hasErr() const { return syntaxErr || mathErr; }

  void skipSpaces() {
    while (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n') pos++;
  }

  // 判断当前位置是否可作为隐式乘法右因子（如 2(3+4)、2pi、3sin30、(1+2)(3+4)）
  bool startsImplicitFactor() {
    skipSpaces();
    char c = s[pos];
    if (c == '(') return true;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      // 排除单独用作乘号的 'x' / 'X'
      if ((c == 'x' || c == 'X') && !((s[pos + 1] >= 'a' && s[pos + 1] <= 'z') || (s[pos + 1] >= 'A' && s[pos + 1] <= 'Z'))) {
        return false;
      }
      return true;
    }
    return false;
  }

  double parseExpression() {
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
        if (!hasErr() && fabs(d) < 1e-15) { mathErr = true; return 0.0; }
        v /= d;
      } else if (startsImplicitFactor()) {
        v *= parsePower();
      } else break;
    }
    return v;
  }

  // 一元正负号优先级低于乘方：确保 -2^2 = -(2^2) = -4，同时 (-2)^2 = 4、2^-3 = 0.125
  double parseUnary() {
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
    skipSpaces();
    if (s[pos] == '(') {
      pos++;
      double v = parseExpression();
      skipSpaces();
      if (s[pos] == ')') pos++;
      else syntaxErr = true;
      return v;
    }
    return parseUnary();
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

    const double DEG2RAD = 3.14159265358979323846 / 180.0;
    if (matchWord("sqrt")) {
      double v = parseArg();
      if (!hasErr() && v < 0.0) { mathErr = true; return 0.0; }
      return sqrt(v);
    }
    if (matchWord("sin")) return sin(parseArg() * DEG2RAD);
    if (matchWord("cos")) return cos(parseArg() * DEG2RAD);
    if (matchWord("tan")) {
      double a = parseArg();
      if (hasErr()) return 0.0;
      double c = cos(a * DEG2RAD);
      if (fabs(c) < 1e-12) { mathErr = true; return 0.0; }
      return sin(a * DEG2RAD) / c;
    }
    if (matchWord("log")) {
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

    if ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.') {
      char* endPtr = nullptr;
      double v = strtod(s + pos, &endPtr);
      if (endPtr == s + pos) { syntaxErr = true; return 0.0; }
      pos = (int)(endPtr - s);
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
  if (fabs(v) < 1e-12) v = 0.0;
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
  if (calcExpr.length() > 0) {
    calcExpr.remove(calcExpr.length() - 1);
  }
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
  if (p.mathErr) {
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
