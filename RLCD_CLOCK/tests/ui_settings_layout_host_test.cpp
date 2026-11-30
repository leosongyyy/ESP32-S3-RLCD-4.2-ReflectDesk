// 验证设置页版式常量之间的相互约束：三段分区不重叠、卡片与露头都装得下。
//
// 这些断言不校验具体像素值（那是设计稿的事），只锁住「改了一个常量忘了改另一个」
// 会立刻炸掉的那几条关系。
#include "ui_settings_layout.h"

#include "ui_settings_contract.h"

#include <assert.h>

int main()
{
    using namespace ui_settings_layout;

    // 纵向三段：状态栏 → 题头 → 内容区 → 操作栏，顺序不能倒挂
    static_assert(kStatusHeight <= kHeaderTop, "header must start below status bar");
    static_assert(kHeaderTop < kContentTop, "content must start below header");
    static_assert(kContentTop < kContentBottom, "content band must be positive");
    static_assert(kContentBottom < kBarY, "action bar must sit below content");

    // 左标签列：三格正好铺满内容区
    static_assert(kTabCount == kSettingsPrimaryCount,
                  "tab column must have one slot per settings group");
    static_assert(kTabHeight * kTabCount == kContentBottom - kContentTop,
                  "tab slots must tile the content band exactly");
    static_assert(kTabX0 < kTabX1, "tab column width must be positive");
    assert(kTabX1 < kCardX0);   // 标签列与卡片列不能压在一起

    // 右卡片列：标题 + 四行 + 脚注必须装得下
    static_assert(kCardX0 < kCardX1, "card column width must be positive");
    assert(kCardX1 <= 400);
    const int full_card = kCardTitleHeight + kSettingsItemCountMax * kCardRowHeight +
                          kCardFootHeight;
    assert(kContentTop + full_card <= kContentBottom);

    // 下一组露头：标准 4 行卡片（网络/声音组）+ 6px 间距之后，
    // 至少要还能露出 kPeekMaxRows 行。系统组是最后一组，下面没有
    // 「下一组」，5 行卡片不需要给露头留空间。
    const int standard_card = kCardTitleHeight + kSettingsItemCount * kCardRowHeight +
                              kCardFootHeight;
    const int peek_top = kContentTop + standard_card + 6;
    assert(peek_top + kCardTitleHeight + kCardRowHeight * kPeekMaxRows <=
           kContentBottom - 2);

    // 行内：图标不压文字，值不压控件，控件不越出卡片右边界
    assert(kRowIconX >= kCardX0);
    assert(kRowIconX + kRowIconSize < kRowTextX);
    assert(kRowTextX < kRowValueRight);
    assert(kRowValueRight < kRowControlRight);
    assert(kRowControlRight < kCardX1);

    // 题头：齿轮要落在文字左侧，文字右边留出页码位置。
    // 纵向按墨迹中心对齐而不是按框顶对齐：12px 字墨迹中心在 top+5，
    // 18px 图标墨迹中心在框内偏下 1px，所以图标框顶会比文字顶高一点。
    assert(kHeaderIconX < kHeaderTextX);
    assert(kHeaderIconX + kHeaderIconSize <= kHeaderTextX);
    assert(kHeaderPageTop >= kHeaderTop);
    const int icon_ink_center = kHeaderIconY + kHeaderIconSize / 2;
    const int text_ink_center = kHeaderTop + 5;
    assert(icon_ink_center - text_ink_center <= 1 &&
           text_ink_center - icon_ink_center <= 1);

    // 操作栏文字在栏内
    assert(kBarY < kBarTextTop);

    return 0;
}
