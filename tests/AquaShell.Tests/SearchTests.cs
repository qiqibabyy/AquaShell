using AquaShell.Search;

namespace AquaShell.Tests;

public class CalculatorTests
{
    [Theory]
    [InlineData("12*8+3", "99")]          // D-AC3
    [InlineData("1+2*3", "7")]
    [InlineData("(1+2)*3", "9")]
    [InlineData("2^10", "1024")]
    [InlineData("2**10", "1024")]
    [InlineData("2^3^2", "512")]
    [InlineData("-2^2", "-4")]
    [InlineData("50%", "0.5")]
    [InlineData("200*10%", "20")]
    [InlineData("sqrt(2)", "1.41421356237")]
    [InlineData("10/4", "2.5")]
    [InlineData("（3＋4）×2", "14")]
    [InlineData("5!", "120")]
    [InlineData("2*pi", "6.28318530718")]
    [InlineData("7 mod 3", "1")]
    [InlineData("1e3+1", "1001")]
    public void Evaluates(string input, string expected)
    {
        Assert.True(Calculator.TryEvaluate(input, out var v), input);
        Assert.Equal(expected, Calculator.Format(v));
    }

    [Theory]
    [InlineData("edge")]
    [InlineData("notepad")]
    [InlineData("42")]
    [InlineData("e")]
    [InlineData("pi")]
    [InlineData("1/0")]
    [InlineData("2+")]
    [InlineData("sqrt(-1)")]
    [InlineData("")]
    [InlineData("记事本")]
    public void RejectsNonExpressions(string input)
    {
        Assert.False(Calculator.TryEvaluate(input, out _));
    }
}

public class PinyinMatcherTests
{
    private static MatchResult M(string name, string q) => PinyinMatcher.Match(name, PinyinMatcher.BuildKey(name), PinyinMatcher.NormalizeQuery(q));

    [Theory]
    [InlineData("记事本", "jsb")]       // D-AC2: initials
    [InlineData("记事本", "jishiben")]  // D-AC2: full pinyin
    [InlineData("记事本", "jishi")]
    [InlineData("记事本", "记事")]
    [InlineData("Notepad", "notepad")]
    [InlineData("Notepad", "note")]
    [InlineData("Visual Studio Code", "vsc")]
    [InlineData("Visual Studio Code", "code")]
    [InlineData("Microsoft Edge", "edge")]   // C-AC3
    [InlineData("微信", "wx")]
    [InlineData("网易云音乐", "wyy")]
    public void Matches(string name, string query) => Assert.True(M(name, query).IsMatch, $"{name} / {query}");

    [Fact]
    public void NoFalsePositives()
    {
        Assert.False(M("记事本", "xyz").IsMatch);
        Assert.False(M("Notepad", "chrome").IsMatch);
    }

    [Fact]
    public void PrefixBeatsPinyinBeatsSubstring()
    {
        int prefix = M("Edge", "ed").Score;
        int pinyin = M("记事本", "jsb").Score;
        int substring = M("Microsoft Edge Dev", "soft").Score;
        Assert.True(prefix > pinyin, $"{prefix} > {pinyin}");
        Assert.True(pinyin > substring, $"{pinyin} > {substring}");
    }

    [Fact]
    public void HighlightsPureChineseInitials()
    {
        var m = M("记事本", "js");
        Assert.Equal(0, m.HighlightStart);
        Assert.Equal(2, m.HighlightLength);
    }
}
