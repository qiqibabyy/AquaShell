using System.Globalization;

namespace AquaShell.Search;

/// <summary>
/// A small controlled expression parser for Spotlight (PRD D3 / D5). No eval.
/// Grammar: + - * / × ÷ ^ (or **) % (postfix percent), mod, parentheses, unary minus,
/// functions sqrt abs sin cos tan asin acos atan ln log log2 exp floor ceil round, constants pi e.
/// Plain numbers are not treated as calculations.
/// </summary>
public static class Calculator
{
    public static bool TryEvaluate(string input, out double value)
    {
        value = 0;
        if (string.IsNullOrWhiteSpace(input) || input.Length > 200) return false;
        var text = Normalize(input);
        try
        {
            var p = new Parser(text);
            value = p.ParseExpression();
            p.SkipSpaces();
            if (!p.AtEnd) return false;
            if (!p.HadOperator) return false;
            return !double.IsNaN(value) && !double.IsInfinity(value);
        }
        catch
        {
            return false;
        }
    }

    public static string Format(double v)
    {
        if (Math.Abs(v) < 1e15 && Math.Abs(v - Math.Round(v)) < 1e-9) return Math.Round(v).ToString("0", CultureInfo.InvariantCulture);
        var s = v.ToString("G12", CultureInfo.InvariantCulture);
        return s.Contains('E') ? s : s.TrimEnd('0').TrimEnd('.');
    }

    private static string Normalize(string s) => s
        .Replace('（', '(').Replace('）', ')').Replace('＋', '+').Replace('－', '-').Replace('＊', '*')
        .Replace('×', '*').Replace('÷', '/').Replace('／', '/').Replace('％', '%').Replace('＾', '^')
        .Replace("**", "^").Replace('，', ',').Replace('。', '.').Trim().TrimEnd('=').Trim();

    private sealed class Parser
    {
        private readonly string _s;
        private int _i;
        public bool HadOperator { get; private set; }

        public Parser(string s) => _s = s;
        public bool AtEnd => _i >= _s.Length;

        public void SkipSpaces()
        {
            while (_i < _s.Length && char.IsWhiteSpace(_s[_i])) _i++;
        }

        private bool Eat(char c)
        {
            SkipSpaces();
            if (_i < _s.Length && _s[_i] == c) { _i++; return true; }
            return false;
        }

        private bool EatWord(string w)
        {
            SkipSpaces();
            if (string.Compare(_s, _i, w, 0, w.Length, StringComparison.OrdinalIgnoreCase) == 0 &&
                (_i + w.Length >= _s.Length || !char.IsLetter(_s[_i + w.Length])))
            {
                _i += w.Length;
                return true;
            }
            return false;
        }

        public double ParseExpression()
        {
            double v = ParseTerm();
            while (true)
            {
                if (Eat('+')) { HadOperator = true; v += ParseTerm(); }
                else if (Eat('-')) { HadOperator = true; v -= ParseTerm(); }
                else return v;
            }
        }

        private double ParseTerm()
        {
            double v = ParseUnary();
            while (true)
            {
                if (Eat('*')) { HadOperator = true; v *= ParseUnary(); }
                else if (Eat('/'))
                {
                    HadOperator = true;
                    double d = ParseUnary();
                    if (d == 0) throw new DivideByZeroException();
                    v /= d;
                }
                else if (EatWord("mod")) { HadOperator = true; v %= ParseUnary(); }
                else return v;
            }
        }

        private double ParseUnary()
        {
            if (Eat('-')) return -ParseUnary();
            if (Eat('+')) return ParseUnary();
            return ParsePower();
        }

        private double ParsePower()
        {
            double b = ParsePostfix();
            if (Eat('^'))
            {
                HadOperator = true;
                double e = ParseUnary(); // right associative: 2^3^2 = 2^9
                return Math.Pow(b, e);
            }
            return b;
        }

        private double ParsePostfix()
        {
            double v = ParsePrimary();
            while (true)
            {
                SkipSpaces();
                // "50%" is a percentage; "%" followed by an operand would be ambiguous, so only postfix is supported.
                if (_i < _s.Length && _s[_i] == '%') { _i++; HadOperator = true; v /= 100; }
                else if (_i < _s.Length && _s[_i] == '!' )
                {
                    _i++;
                    HadOperator = true;
                    if (v < 0 || v > 170 || v != Math.Floor(v)) throw new ArgumentException("factorial");
                    double f = 1;
                    for (int k = 2; k <= (int)v; k++) f *= k;
                    v = f;
                }
                else return v;
            }
        }

        private double ParsePrimary()
        {
            SkipSpaces();
            if (Eat('('))
            {
                double v = ParseExpression();
                if (!Eat(')')) throw new FormatException("missing )");
                return v;
            }
            if (_i < _s.Length && (char.IsDigit(_s[_i]) || _s[_i] == '.')) return ParseNumber();
            if (_i < _s.Length && char.IsLetter(_s[_i]))
            {
                int start = _i;
                while (_i < _s.Length && char.IsLetterOrDigit(_s[_i])) _i++;
                var name = _s[start.._i].ToLowerInvariant();
                switch (name)
                {
                    case "pi": case "π": return Math.PI;
                    case "e": return Math.E;
                }
                if (!Eat('(')) throw new FormatException("unknown identifier");
                double a = ParseExpression();
                if (!Eat(')')) throw new FormatException("missing )");
                HadOperator = true;
                return name switch
                {
                    "sqrt" => a < 0 ? throw new ArgumentException() : Math.Sqrt(a),
                    "abs" => Math.Abs(a),
                    "sin" => Math.Sin(a),
                    "cos" => Math.Cos(a),
                    "tan" => Math.Tan(a),
                    "asin" => Math.Asin(a),
                    "acos" => Math.Acos(a),
                    "atan" => Math.Atan(a),
                    "ln" => Math.Log(a),
                    "log" => Math.Log10(a),
                    "log2" => Math.Log2(a),
                    "exp" => Math.Exp(a),
                    "floor" => Math.Floor(a),
                    "ceil" => Math.Ceiling(a),
                    "round" => Math.Round(a, MidpointRounding.AwayFromZero),
                    _ => throw new FormatException("unknown function"),
                };
            }
            if (_i < _s.Length && _s[_i] == 'π') { _i++; return Math.PI; }
            throw new FormatException("unexpected input");
        }

        private double ParseNumber()
        {
            int start = _i;
            while (_i < _s.Length && (char.IsDigit(_s[_i]) || _s[_i] == '.' || _s[_i] == '_')) _i++;
            if (_i < _s.Length && (_s[_i] == 'e' || _s[_i] == 'E') && _i + 1 < _s.Length && (char.IsDigit(_s[_i + 1]) || _s[_i + 1] is '-' or '+'))
            {
                _i += 2;
                while (_i < _s.Length && char.IsDigit(_s[_i])) _i++;
            }
            var text = _s[start.._i].Replace("_", "");
            return double.Parse(text, NumberStyles.Float, CultureInfo.InvariantCulture);
        }
    }
}
