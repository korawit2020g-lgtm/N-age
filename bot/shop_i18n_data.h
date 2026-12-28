#pragma once
#include <string>
#include "client_i18n.h"

namespace nage::shop_i18n {

struct BiText {
    int id;
    const wchar_t* thTitle;
    const wchar_t* enTitle;
    const wchar_t* enDesc;
    const wchar_t* zhTitle;
    const wchar_t* zhDesc;
};

struct BossText {
    int id;
    const wchar_t* enName;
    const wchar_t* enMap;
    const wchar_t* enNote;
    const wchar_t* zhName;
    const wchar_t* zhMap;
    const wchar_t* zhNote;
};

struct MatText {
    const wchar_t* thLabel;
    const wchar_t* enLabel;
    const wchar_t* zhLabel;
};

static const BiText kMallTexts[] = {
    { 1, L"เซ็ตแฟชั่นนาวิกโยธิน (3 ชิ้น)", L"Marine Fashion Set (3 pcs)", L"Marine top + pants + steel helmet full set", L"海军时装套装（3件）", L"海军上衣 + 海军长裤 + 海军钢盔 完整套装" },
    { 2, L"เซ็ตนักแข่งรถ Red Racer (3 ชิ้น)", L"Red Racer Set (3 pcs)", L"Stylish racing jacket + pants + helmet set", L"红色赛车手套装（3件）", L"赛车服 + 赛车裤 + 赛车头盔 酷炫套装" },
    { 3, L"เซ็ตซานต้าครอส (3 ชิ้น)", L"Santa Claus Set (3 pcs)", L"Santa jacket + pants + hat full set", L"圣诞老人套装（3件）", L"圣诞上衣 + 圣诞长裤 + 圣诞帽 完整套装" },
    { 4, L"เซ็ตนักเรียนหญิง (3 ชิ้น)", L"Schoolgirl Set (3 pcs)", L"Schoolgirl top + skirt/pants + cap", L"女学生套装（3件）", L"女学生上衣 + 裤子/短裙 + 学生帽" },
    { 5, L"เซ็ตฟุตบอลโลก (3 ชิ้น)", L"World Cup Set (3 pcs)", L"World Cup jersey + shorts + cap", L"世界杯套装（3件）", L"世界杯球衣 + 球裤 + 足球帽" },
    { 6, L"เซ็ตชุดแต่งงานจีน + ผ้าคลุมเจ้าสาว", L"Chinese Wedding Set + Veil", L"Traditional Chinese wedding outfit with bridal veil", L"中式婚服套装 + 新娘头纱", L"喜庆中式婚礼服，附带新娘面纱" },
    { 7, L"แขนเทวดา & แขนปีศาจ (คู่แรร์)", L"Angel & Devil Arms (Rare Pair)", L"Classic Angel Arm + Devil Arm accessories", L"天使之臂 & 恶魔之臂（稀有对）", L"经典天使之臂 + 恶魔之臂饰品组合" },
    { 8, L"มอเตอร์ไซค์ดาวแห่งอนาคต", L"Future Star Bike", L"Futuristic fast city motorbike", L"未来之星摩托", L"未来风格高速城市摩托车" },
    { 9, L"มอเตอร์ไซค์กาลอวกาศสีรุ้ง", L"Rainbow Spacetime Bike", L"Top-tier futuristic rainbow motorbike", L"彩虹时空摩托", L"顶级炫彩时空摩托车" },
    { 10, L"การ์ดคูณ EXP x2", L"EXP x2 Card", L"Doubles EXP gain while leveling", L"双倍经验卡（EXP x2）", L"练级获得经验值提升至2倍" },
    { 11, L"การ์ดเปลี่ยนทรงผม/หน้าตา", L"Hair / Face Change Card", L"Customize your character's hair or face", L"发型/脸型变更卡", L"自由重新定制角色外貌" },
    { 12, L"แพ็กอัญมณีทองคำ + ถุงโชคดี", L"AttoGold Gem + Lucky Bag Pack", L"1x AttoGold Gem + 2x Lucky Bag", L"黄金宝石 + 福袋礼包", L"黄金宝石 x1 + 福袋 x2" },
    { 13, L"การ์ดคูณ EXP x2 (แต้มออนไลน์)", L"EXP x2 Card (Online Points)", L"Redeem free using Online Points earned in-game", L"双倍经验卡（在线积分）", L"使用在线积分免费兑换" },
    { 14, L"การ์ดเปลี่ยนทรงผม (แต้มออนไลน์)", L"Hair Change Card (Online Points)", L"Change your hairstyle or face immediately", L"发型变更卡（在线积分）", L"立即更换角色发型或脸型" },
    { 15, L"ถุงโชคดี x2 (แต้มออนไลน์)", L"Lucky Bag x2 (Online Points)", L"2 random reward bags with in-game items", L"福袋 x2（在线积分）", L"随机开出游戏道具与奖励 2袋" },
    { 16, L"โทรโข่ง x2 (แต้มออนไลน์)", L"Megaphone x2 (Online Points)", L"Broadcast server-wide message (2 pcs)", L"小喇叭 x2（在线积分）", L"全服喊话道具 2个" },
    { 17, L"เซ็ตทหารสนามรบ (3 ชิ้น)", L"Combat Soldier Set (3 pcs)", L"Soldier top + pants + helmet (DEF+17, AP+5, HP+7)", L"野战军人套装（3件）", L"军服 + 军裤 + 军盔（DEF+17, AP+5, HP+7）" },
    { 18, L"เซ็ตฮาวายซัมเมอร์ (2 ชิ้น)", L"Hawaii Summer Set (2 pcs)", L"Bright Hawaii shirt + shorts (2-piece set)", L"夏威夷夏日套装（2件）", L"夏威夷衬衫 + 短裤 清凉2件套" },
    { 19, L"เซ็ตแสงตะวัน (2 ชิ้น)", L"Sunlight Set (2 pcs)", L"Full 2-piece Sunlight fashion set", L"阳光套装（2件）", L"完整2件套阳光时装，亮眼出众" },
    { 20, L"ชุดกังฟู (สายสปีด)", L"Kung Fu Outfit (Speed)", L"Stat outfit (Speed+8, HP+150, DP+80, ASPD+3)", L"功夫服（速度型）", L"属性时装（移速+8, HP+150, DP+80, 攻速+3）" },
    { 21, L"ชุดนักโทษสุดป่วน", L"Prisoner Outfit", L"Mischievous stat outfit (Speed+8, HP+150, DP+80)", L"搞怪囚服", L"趣味属性时装（移速+8, HP+150, DP+80）" },
    { 22, L"ปีกนางฟ้า", L"Angel Wings", L"Gorgeous angel wing accessory for every map", L"天使之翼", L"华丽天使翅膀饰品，全地图闪耀" },
    { 23, L"แขนพระเจ้า", L"God Arm", L"Rare God Arm accessory (ATK+14, DEF+14, HP+33)", L"神之臂", L"稀有神之臂饰品（ATK+14, DEF+14, HP+33）" },
    { 24, L"แว่นตาเสี่ยวหม่าเกอ", L"Xiaoma Glasses", L"Stat fashion glasses (HP+80, AP+35, DP+15)", L"小马哥墨镜", L"属性时装眼镜（HP+80, AP+35, DP+15）" },
    { 25, L"หน้ากากกวางเรนเดียร์", L"Reindeer Mask", L"Cute stat fashion mask (HP+80, AP+35, DP+15)", L"驯鹿面具", L"可爱属性时装面具（HP+80, AP+35, DP+15）" },
    { 26, L"หมวกจอมซนน้อย (รุ่นสเตตัส)", L"Little Rascal Hat (Stats)", L"All-round hat (Speed+5, HP+100, AP+15, DP+50)", L"小淘气帽（属性版）", L"全能时装帽（移速+5, HP+100, AP+15, DP+50）" },
    { 27, L"หมวกลูกกวาด", L"Candy Hat", L"Candy fashion hat (Speed+5, HP+100, AP+20)", L"糖果帽", L"糖果时装帽（移速+5, HP+100, AP+20）" },
    { 28, L"หมวกกล่องของขวัญ", L"Gift Box Hat", L"Gift box fashion hat (Speed+5, HP+80, DP+65)", L"礼盒帽", L"礼盒时装帽（移速+5, HP+80, DP+65）" },
    { 29, L"หมวกระเบิด", L"Bomb Hat", L"Combat bomb hat (Speed+5, HP+80, AP+25)", L"炸弹帽", L"战斗风时装帽（移速+5, HP+80, AP+25）" },
    { 30, L"รองเท้าสเกตแม่เหล็กลอยตัว", L"Magnetic Hover Skates", L"Hover skates granting movement speed (+10)", L"磁悬浮滑冰鞋", L"悬浮滑冰鞋，移动速度 +10" },
    { 31, L"สกูตเตอร์แกะน้อย 50cc", L"Little Sheep Scooter 50cc", L"Cute starter scooter for smooth city riding", L"小绵羊踏板车 50cc", L"可爱新手踏板车，城市代步轻便" },
    { 32, L"มอเตอร์ไซค์พายุจิ๋ว 400cc", L"Mini Storm Bike 400cc", L"Classic 400cc motorbike with zippy speed", L"小风暴摩托 400cc", L"经典400cc摩托车，速度灵敏" },
    { 33, L"มอเตอร์ไซค์ฮาร์เลย์ 1500cc", L"Harley 1500cc", L"Cool Harley big bike with powerful engine", L"哈雷 1500cc", L"酷炫哈雷重型摩托，动力澎湃" },
    { 34, L"มอเตอร์ไซค์ดาวตกสีแดง", L"Red Meteor Bike", L"Fiery red meteor-themed motorbike", L"赤红流星摩托", L"烈焰红流星涂装摩托车" },
    { 35, L"มอเตอร์ไซค์เปลวไฟสีน้ำเงิน", L"Blue Flame Bike", L"Cool blue flame-themed motorbike", L"蓝焰摩托", L"酷炫蓝色火焰涂装摩托车" },
    { 36, L"มอเตอร์ไซค์สายรุ้งสีน้ำเงิน", L"Rainbow Bike (Blue)", L"Rainbow series motorbike — Blue edition", L"彩虹摩托（蓝）", L"彩虹系列摩托车 蓝色款" },
    { 37, L"มอเตอร์ไซค์สายรุ้งสีแดง", L"Rainbow Bike (Red)", L"Rainbow series motorbike — Red edition", L"彩虹摩托（红）", L"彩虹系列摩托车 红色款" },
    { 38, L"มอเตอร์ไซค์สายรุ้งสีขาว", L"Rainbow Bike (White)", L"Rainbow series motorbike — White edition", L"彩虹摩托（白）", L"彩虹系列摩托车 纯白款" },
    { 39, L"มอเตอร์ไซค์สายรุ้งสีดำ", L"Rainbow Bike (Black)", L"Rainbow series motorbike — Black edition", L"彩虹摩托（黑）", L"彩虹系列摩托车 酷黑款" },
    { 40, L"มอเตอร์ไซค์เฮนิส", L"Henis Bike", L"Limited edition sharp-styled motorbike", L"海尼斯摩托", L"限量版锐利造型摩托车" },
    { 41, L"มอเตอร์ไซค์คริสตัลดุร้าย", L"Fierce Crystal Bike", L"Rare dazzling crystal motorbike", L"狂野水晶摩托", L"稀有炫目水晶摩托车" },
    { 42, L"มอเตอร์ไซค์ดาวเหนือ", L"Polaris Bike", L"Luxury premium Polaris vehicle", L"北极星摩托", L"尊享豪华北极星座驾" },
    { 43, L"พาหนะแสงเงาความเร็วสูง", L"Hyper Light Speed Vehicle", L"Top-tier speed and design vehicle", L"极光疾速载具", L"顶级速度与造型座驾" },
    { 44, L"สเกตบอร์ด", L"Skateboard", L"Street skateboard for stylish riding", L"滑板", L"街头风滑板，潇洒穿行全城" },
    { 45, L"บัตรเปลี่ยนชื่อตัวละคร", L"Name Change Card", L"Rename your character instantly", L"角色改名卡", L"立即更改角色名称，无需删号" },
    { 46, L"บัตรลดค่าอาชญากรรม (ล้างหัวแดง)", L"Crime Reduction Card (PK Clear)", L"Reduces crime points and clears red-name", L"减罪卡（消红名）", L"降低罪恶值并清除红名状态" },
    { 47, L"บัตรคูณค่าประสบการณ์ชื่อเสียง x2", L"Honor EXP x2 Card", L"Doubles honor/fame EXP gain while leveling", L"声望经验双倍卡", L"练级时声望经验获取翻倍" },
    { 48, L"บัตร EXP +20%", L"EXP +20% Card", L"Increases EXP gain by 20%", L"经验 +20% 卡", L"经验值（EXP）获取提升 20%" },
    { 49, L"บัตรทักษะต่อสู้ +20%", L"Attack Skill +20% Card", L"Increases combat skill EXP by 20%", L"战斗技能 +20% 卡", L"战斗技能经验提升 20%" },
    { 50, L"บัตรทักษะป้องกัน +20%", L"Defense Skill +20% Card", L"Increases defense skill EXP by 20%", L"防御技能 +20% 卡", L"防御技能经验提升 20%" },
    { 51, L"แตรเล็ก (โทรโข่ง) x5", L"Small Horn (Megaphone) x5", L"5x server-wide broadcast megaphones", L"小喇叭 x5", L"全服喊话道具 5个" },
    { 52, L"แหวนมนตราแห่งรัก", L"Ring of Eternal Love", L"Special ring for couples and social play", L"挚爱魔戒", L"情侣与社交专用特殊戒指" },
    { 53, L"แพ็กบัตรวาร์ป x5", L"Warp Card Pack x5", L"5x convenient instant warp cards", L"传送卡礼包 x5", L"便捷瞬间传送卡 5张" },
    { 54, L"แพ็กบัตรวาร์ปห้องบอสป้อมทะเลทราย x3", L"Desert Fort Boss Warp x3", L"3x direct warps to Desert Fort Boss room", L"沙漠堡垒Boss传送卡 x3", L"直达沙漠堡垒Boss房 3张" },
    { 55, L"กล่องของขวัญสีน้ำเงิน x3", L"Blue Gift Box x3", L"3x random blue gift boxes", L"蓝色礼盒 x3", L"蓝色随机礼盒 3个" },
    { 56, L"อัญมณีนาโน A–C (แพ็ก 3 ชิ้น)", L"NanoGem A-C Pack (3 pcs)", L"Set of NanoGem A, B, and C (3 pcs)", L"纳米宝石 A–C 礼包（3颗）", L"包含纳米宝石 A、B、C 各1颗" },
    { 57, L"อาวุธแฟนซี: ร่มราชันสวรรค์", L"Fancy Weapon: Heavenly Umbrella", L"Rare fancy Heavenly King Umbrella", L"趣味武器：天王之伞", L"稀有华丽天王之伞外观武器" },
    { 58, L"อาวุธแฟนซี: ช่อดอกไม้เจ้าสาว", L"Fancy Weapon: Bridal Bouquet", L"Limited fancy Bridal Bouquet weapon", L"趣味武器：新娘捧花", L"限量甜美新娘捧花外观武器" },
    { 59, L"อาวุธแฟนซี: ไม้เทนนิสโลหะ", L"Fancy Weapon: Metal Tennis Racket", L"Cool fancy Metal Tennis Racket weapon", L"趣味武器：金属网球拍", L"酷炫金属网球拍外观武器" },
    { 60, L"รองเท้าอินไลน์สเกต (แต้มออนไลน์)", L"Inline Skates (Online Points)", L"Redeem free with OP; movement speed (+5)", L"直排轮滑鞋（在线积分）", L"使用在线积分免费兑换，移速 +5" },
    { 61, L"แว่นตาแฮร์รี่ พอตเตอร์ (แต้มออนไลน์)", L"Harry Potter Glasses (OP)", L"Popular fashion glasses for Online Points", L"哈利波特眼镜（在线积分）", L"人气时装眼镜，使用在线积分兑换" },
    { 62, L"แว่นตารูปหัวใจ (แต้มออนไลน์)", L"Heart Glasses (OP)", L"Heart-shaped fashion glasses for OP", L"爱心眼镜（在线积分）", L"爱心造型时装眼镜，使用在线积分兑换" },
    { 63, L"หน้ากากแพนด้า (แต้มออนไลน์)", L"Panda Mask (OP)", L"Cute panda mask for Online Points", L"熊猫面具（在线积分）", L"可爱熊猫面具，使用在线积分兑换" },
    { 64, L"บัตร EXP +20% (แต้มออนไลน์)", L"EXP +20% Card (Online Points)", L"Boost EXP by 20% using Online Points", L"经验 +20% 卡（在线积分）", L"使用在线积分轻松兑换经验加成" },
    { 65, L"บัตรลดค่าอาชญากรรม (แต้มออนไลน์)", L"Crime Reduction Card (OP)", L"Clear crime/red-name using Online Points", L"减罪卡（在线积分）", L"使用在线积分消减罪恶值/红名" },
    { 66, L"สกูตเตอร์แกะน้อย 50cc (แต้มออนไลน์)", L"Little Sheep Scooter 50cc (OP)", L"Cute scooter redeemable with Online Points", L"小绵羊踏板车 50cc（在线积分）", L"使用累积在线积分兑换可爱踏板车" },
    { 67, L"สัตว์เลี้ยงสายหมัด: สือก่านตัง", L"Martial Pet: Gantang Lion", L"Martial Pet (Hero, Martial 20+) STR+15, DEX+10, HP+300, AP+45, DP+45, Hit+5%, Def+5%", L"拳系宠物：石敢当", L"拳系专属宠物（Hero, 格斗20+）STR+15, DEX+10, HP+300, AP+45, DP+45, 命中+5%, 防御+5%" },
    { 68, L"สัตว์เลี้ยงสายดาบ: ปีศาจน้อย", L"Brandish Pet: LilDevil Imp", L"Brandish Pet (Hero, Brandish 20+) STR+15, DEX+15, HP+250, AP+55, DP+35, Hit+5%, Def+5%", L"剑系宠物：小恶魔", L"剑系专属宠物（Hero, 刀剑20+）STR+15, DEX+15, HP+250, AP+55, DP+35, 命中+5%, 防御+5%" },
    { 69, L"สัตว์เลี้ยงสายเวทย์: ดาวดวงน้อย", L"Chakra Pet: Twinkle Star", L"Chakra Pet (Hero, Chakra 20+) ESP+15, SPT+15, HP+200, SP+250, AP+55, DP+35, Hit+5%, Def+5%", L"超能宠物：闪亮之星", L"超能专属宠物（Hero, 念力20+）ESP+15, SPT+15, HP+200, SP+250, AP+55, DP+35, 命中+5%, 防御+5%" },
    { 70, L"สัตว์เลี้ยงสายปืน: สุ่ยติงตัง", L"Prana Pet: Dingtang Drop", L"Prana Pet (Hero, Prana 20+) ESP+15, SPT+10, DEX+10, HP+250, SP+150, AP+50, DP+40, Hit+8%, Def+5%", L"枪系宠物：水叮当", L"枪系专属宠物（Hero, 射击20+）ESP+15, SPT+10, DEX+10, HP+250, SP+150, AP+50, DP+40, 命中+8%, 防御+5%" },
    { 72, L"SH-WarGod Fist", L"SH-WarGod Fist", L"S-Hero Martial weapon (Hero Tier 2 required)", L"SH-战神之拳", L"S-Hero 格斗武器（需 Hero 2阶）" },
    { 73, L"SH-Judge Blade", L"SH-Judge Blade", L"S-Hero Brandish weapon (Hero Tier 2 required)", L"SH-审判之刃", L"S-Hero 刀剑武器（需 Hero 2阶）" },
    { 74, L"SH-Pharaoh Wand", L"SH-Pharaoh Wand", L"S-Hero Chakra weapon (Hero Tier 2 required)", L"SH-法老权杖", L"S-Hero 念力武器（需 Hero 2阶）" },
    { 75, L"SH-Aegis Cannon", L"SH-Aegis Cannon", L"S-Hero Prana weapon (Hero Tier 2 required)", L"SH-神盾加农炮", L"S-Hero 射击武器（需 Hero 2阶）" },
    { 76, L"SH-Aegis Helm", L"SH-Aegis Helm", L"S-Hero Unisex Helm (Hero Tier 2 required)", L"SH-神盾头盔", L"S-Hero 通用头盔（需 Hero 2阶）" },
    { 77, L"SH-Aegis Mask", L"SH-Aegis Mask", L"S-Hero Unisex Mask (Hero Tier 2 required)", L"SH-神盾面罩", L"S-Hero 通用面罩（需 Hero 2阶）" },
    { 78, L"SH-Aegis Armor", L"SH-Aegis Armor", L"S-Hero Unisex Armor (Hero Tier 2 required)", L"SH-神盾战甲", L"S-Hero 通用上衣（需 Hero 2阶）" },
    { 79, L"SH-Aegis Boots", L"SH-Aegis Boots", L"S-Hero Unisex Boots (Hero Tier 2 required)", L"SH-神盾战靴", L"S-Hero 通用战靴（需 Hero 2阶）" },
    { 80, L"SH-Aegis Pants", L"SH-Aegis Pants", L"S-Hero Unisex Pants (Hero Tier 2 required)", L"SH-神盾战裤", L"S-Hero 通用长裤（需 Hero 2阶）" },
    { 81, L"SH-Gantang Lion", L"SH-Gantang Lion", L"S-Hero Martial Pet (Hero Tier 2 required)", L"SH-石敢当", L"S-Hero 格斗宠物（需 Hero 2阶）" },
    { 82, L"SH-LilDevil Imp", L"SH-LilDevil Imp", L"S-Hero Brandish Pet (Hero Tier 2 required)", L"SH-小恶魔", L"S-Hero 刀剑宠物（需 Hero 2阶）" },
    { 83, L"SH-Twinkle Star", L"SH-Twinkle Star", L"S-Hero Chakra Pet (Hero Tier 2 required)", L"SH-闪亮之星", L"S-Hero 念力宠物（需 Hero 2阶）" },
    { 84, L"SH-DingtangDrop", L"SH-DingtangDrop", L"S-Hero Prana Pet (Hero Tier 2 required)", L"SH-水叮当", L"S-Hero 射击宠物（需 Hero 2阶）" },
};

static const BiText kCraftTexts[] = {
    { 1, L"คราฟต์การ์ดคูณ EXP x2 (พิเศษ)", L"Craft EXP x2 Card (Special)", L"Use 2x Lucky Bag + Online Points to craft EXP x2 Card", L"合成双倍经验卡（特惠）", L"消耗福袋 x2 + 在线积分合成双倍经验卡" },
    { 2, L"คราฟต์ชุดนาวิกโยธิน (เสื้อ)", L"Craft Marine Top", L"Use 1x AttoGold Gem + EP to craft Marine Top", L"合成海军上衣", L"消耗黄金宝石 x1 + EP 制作海军上衣" },
    { 3, L"คราฟต์มอเตอร์ไซค์ฮาร์เลย์ 1500cc", L"Craft Harley 1500cc", L"Use 2x AttoGold Gem + EP to assemble Harley 1500cc", L"合成哈雷 1500cc", L"消耗黄金宝石 x2 + EP 组装哈雷 1500cc" },
    { 4, L"หลอมอัญมณีทองคำ (Gold Gem)", L"Smelt AttoGold Gem", L"Use 3x Lucky Bag + EP to smelt AttoGold Gem", L"熔炼黄金宝石（Gold Gem）", L"消耗福袋 x3 + EP 熔炼黄金宝石" },
    { 5, L"คราฟต์โทรโข่งประกาศ x2", L"Craft Megaphone x2", L"Trade 1x Hair Change Card for 2x Megaphones", L"合成小喇叭 x2", L"消耗发型变更卡 x1 兑换小喇叭 x2" },
    { 15, L"SH-WarGod Fist", L"SH-WarGod Fist", L"Craft S-Hero Martial Fist (AttoGold Gem x5 + 150 OP + 80 EP)", L"SH-战神之拳", L"合成 S-Hero 格斗拳套（黄金宝石 x5 + 150 OP + 80 EP）" },
    { 16, L"SH-Judge Blade", L"SH-Judge Blade", L"Craft S-Hero Brandish Blade (AttoGold Gem x5 + 150 OP + 80 EP)", L"SH-审判之刃", L"合成 S-Hero 刀剑（黄金宝石 x5 + 150 OP + 80 EP）" },
    { 17, L"SH-Pharaoh Wand", L"SH-Pharaoh Wand", L"Craft S-Hero Chakra Wand (AttoGold Gem x5 + 150 OP + 80 EP)", L"SH-法老权杖", L"合成 S-Hero 念力法杖（黄金宝石 x5 + 150 OP + 80 EP）" },
    { 18, L"SH-Aegis Cannon", L"SH-Aegis Cannon", L"Craft S-Hero Prana Cannon (AttoGold Gem x5 + 150 OP + 80 EP)", L"SH-神盾加农炮", L"合成 S-Hero 射击加农炮（黄金宝石 x5 + 150 OP + 80 EP）" },
    { 19, L"SH-Aegis Armor", L"SH-Aegis Armor", L"Craft S-Hero Unisex Armor (AttoGold Gem x3 + 100 OP + 50 EP)", L"SH-神盾战甲", L"合成 S-Hero 通用上衣（黄金宝石 x3 + 100 OP + 50 EP）" },
    { 20, L"SH-Aegis Helm", L"SH-Aegis Helm", L"Craft S-Hero Unisex Helm (AttoGold Gem x2 + 80 OP + 40 EP)", L"SH-神盾头盔", L"合成 S-Hero 通用头盔（黄金宝石 x2 + 80 OP + 40 EP）" },
    { 21, L"SH-Aegis Mask", L"SH-Aegis Mask", L"Craft S-Hero Unisex Mask (AttoGold Gem x2 + 80 OP + 40 EP)", L"SH-神盾面罩", L"合成 S-Hero 通用面罩（黄金宝石 x2 + 80 OP + 40 EP）" },
    { 22, L"SH-Aegis Boots", L"SH-Aegis Boots", L"Craft S-Hero Unisex Boots (AttoGold Gem x2 + 80 OP + 40 EP)", L"SH-神盾战靴", L"合成 S-Hero 通用战靴（黄金宝石 x2 + 80 OP + 40 EP）" },
    { 23, L"SH-Aegis Pants", L"SH-Aegis Pants", L"Craft S-Hero Unisex Pants (AttoGold Gem x3 + 90 OP + 45 EP)", L"SH-神盾战裤", L"合成 S-Hero 通用长裤（黄金宝石 x3 + 90 OP + 45 EP）" },
};

static const BiText kVipTexts[] = {
    { 1, L"VIP 7 วัน (Silver Pass)", L"VIP 7 Days (Silver Pass)", L"Online Pts x2 • Check-in +20 OP / +5 EP • Mall 10% off • [VIP] Ranking tag", L"VIP 7天（白银卡）", L"在线积分 x2 • 签到额外 +20 OP / +5 EP • 商城9折 • 排行榜 [VIP] 标识" },
    { 2, L"VIP 30 วัน (Gold Pass)", L"VIP 30 Days (Gold Pass)", L"Online Pts x2 • Check-in +40 OP / +10 EP • Mall 15% off • [VIP] Ranking tag", L"VIP 30天（黄金卡）", L"在线积分 x2 • 签到额外 +40 OP / +10 EP • 商城8.5折 • 排行榜 [VIP] 标识" },
};

static const BiText kMissionTexts[] = {
    { 1, L"ภารกิจรายวัน: ออนไลน์ครบ 60 นาที", L"Daily: Online 60 Minutes", L"Stay online 60 minutes today to earn EP and Lucky Bag", L"每日任务：在线满 60 分钟", L"今日累计在线满 60 分钟，领取 EP 与福袋" },
    { 2, L"ภารกิจรายวัน: ล่าบอสประจำวัน 1 ตัว", L"Daily: Defeat 1 Boss", L"Defeat at least 1 recorded boss today", L"每日任务：击杀 1 只 Boss", L"今日至少击杀 1 只记录在案的 Boss" },
    { 3, L"ภารกิจรายสัปดาห์: เช็คอินต่อเนื่อง 5 วัน", L"Weekly: 5-Day Check-in Streak", L"Check in 5 consecutive days to earn EP and EXP x2 Card", L"每周任务：连续签到 5 天", L"连续每日签到满 5 天，领取 EP 与双倍经验卡" },
    { 4, L"ภารกิจรายสัปดาห์: ออนไลน์ครบ 300 นาที", L"Weekly: Online 300 Minutes", L"Accumulate 300 online minutes this week for AttoGold Gem & EP", L"每周任务：在线满 300 分钟", L"本周累计在线满 300 分钟，领取黄金宝石与 EP" },
};

static const BiText kLevelTexts[] = {
    { 1, L"บรรลุ Lv 10 — เริ่มต้นการผจญภัย", L"Reach Lv 10 — Start of Adventure", L"1x Lucky Bag + 20 Online Points", L"达到 Lv 10 — 冒险启程", L"福袋 x1 + 20 在线积分" },
    { 2, L"บรรลุ Lv 30 — นักสู้หน้าใหม่", L"Reach Lv 30 — Rising Fighter", L"EXP x2 Card + 30 Online Points", L"达到 Lv 30 — 新锐斗士", L"双倍经验卡 + 30 在线积分" },
    { 3, L"บรรลุ Lv 50 — เปลี่ยนลุคสุดเท่", L"Reach Lv 50 — Fresh New Look", L"Hair Change Card + 2x Lucky Bag + 50 OP", L"达到 Lv 50 — 焕然一新", L"发型变更卡 + 福袋 x2 + 50 在线积分" },
    { 4, L"บรรลุ Lv 70 — เสียงดังทั้งเมือง", L"Reach Lv 70 — Voice of the City", L"2x Megaphone + EXP x2 Card + 70 OP", L"达到 Lv 70 — 响彻全城", L"小喇叭 x2 + 双倍经验卡 + 70 在线积分" },
    { 5, L"บรรลุ Lv 80 — แฟชั่นซัมเมอร์เสื้อ", L"Reach Lv 80 — Summer Shirt", L"Hawaii Shirt + 80 Online Points", L"达到 Lv 80 — 夏日衬衫", L"夏威夷衬衫 + 80 在线积分" },
    { 6, L"บรรลุ Lv 90 — แฟชั่นซัมเมอร์กางเกง", L"Reach Lv 90 — Summer Shorts", L"Hawaii Shorts + 100 Online Points", L"达到 Lv 90 — 夏日短裤", L"夏威夷短裤 + 100 在线积分" },
    { 7, L"บรรลุ Lv 100 — เส้นทางฮีโร่", L"Reach Lv 100 — Path of the Hero", L"1x AttoGold Gem + EXP x2 Card + 150 OP", L"达到 Lv 100 — 英雄之路", L"黄金宝石 x1 + 双倍经验卡 + 150 在线积分" },
    { 8, L"บรรลุ Lv 110 — ตำนานนักซิ่ง", L"Reach Lv 110 — Legend Rider", L"Harley 1500cc + 200 Online Points", L"达到 Lv 110 — 传奇车手", L"哈雷 1500cc + 200 在线积分" },
};

static const BiText kTierTexts[] = {
    { 1, L"สะสมครบ 100 บาท — แพ็กเริ่มต้นสายฟาร์ม", L"Top-up 100 THB — Starter Farm Pack", L"EXP x2 Card + Hair Card + 2x Lucky Bag", L"累计充值 100 泰铢 — 练级入门包", L"双倍经验卡 + 发型变更卡 + 福袋 x2" },
    { 2, L"สะสมครบ 300 บาท — เซ็ตแฟชั่นฮาวายซัมเมอร์", L"Top-up 300 THB — Hawaii Summer Set", L"Hawaii Shirt + Shorts + Megaphone", L"累计充值 300 泰铢 — 夏威夷夏日套装", L"夏威夷衬衫 + 短裤 + 全服小喇叭" },
    { 3, L"สะสมครบ 500 บาท — เซ็ตทหารป่า + ฮาร์เลย์ 1500cc", L"Top-up 500 THB — Soldier Set + Harley 1500cc", L"Full 3-pc Soldier Set + Harley 1500cc", L"累计充值 500 泰铢 — 野战军人套装 + 哈雷 1500cc", L"野战军人 3件套 + 哈雷 1500cc" },
    { 4, L"สะสมครบ 1,000 บาท — เซ็ตนักแข่ง Red Racer + เปลวเพลิงสีฟ้า", L"Top-up 1,000 THB — Red Racer + Blue Flame", L"Red Racer 3-pc Set + Blue Flame Bike + AttoGold Gem", L"累计充值 1,000 泰铢 — 红色赛车手 + 蓝焰摩托", L"赛车手 3件套 + 蓝焰摩托 + 黄金宝石" },
    { 5, L"สะสมครบ 3,000 บาท — เซ็ตนาวิกโยธิน + แขนพระเจ้า + แสงความเร็วสูง", L"Top-up 3,000 THB — Marine + God Arm + Hyper Light", L"Marine Set + God Arm + Hyper Light Vehicle + 3x AttoGold Gem", L"累计充值 3,000 泰铢 — 海军套装 + 神之臂 + 极光载具", L"海军完整套装 + 神之臂 + 极光疾速载具 + 黄金宝石 x3" },
};

static const BossText kBossTexts[] = {
    { 1, L"Field Boss", L"Field 1", L"Spawns every 4 hours (UTC+7)", L"野外 Boss", L"Field 1", L"每4小时刷新（曼谷时间 UTC+7）" },
    { 2, L"Dungeon 1 Boss", L"Dungeon 1-2", L"Recommended for starter-mid parties", L"地下城 1 Boss", L"Dungeon 1-2", L"适合初中级组队挑战" },
    { 3, L"Dungeon 3 Boss", L"Dungeon 3-2", L"Drops high-tier rare gear", L"地下城 3 Boss", L"Dungeon 3-2", L"掉落高阶稀有装备" },
    { 4, L"Twall Boss", L"Twall Boss", L"Major daily boss with special rewards", L"时空之墙 Boss（Twall）", L"Twall Boss", L"每日大型 Boss，丰厚特别奖励" },
};

static const MatText kMatTexts[] = {
    { L"ถุงโชคดี", L"Lucky Bag", L"福袋" },
    { L"อัญมณีทองคำ", L"AttoGold Gem", L"黄金宝石" },
    { L"การ์ดเปลี่ยนทรงผม", L"Hair Change Card", L"发型变更卡" },
    { L"AttoGold Gem", L"AttoGold Gem", L"黄金宝石" },
};

template <size_t N>
inline void ApplyBiTextById(const BiText (&tbl)[N], int id, std::wstring& title, std::wstring& desc) {
    ClientLang lang = GetClientLang();
    if (lang == ClientLang::Th) return;
    for (size_t i = 0; i < N; ++i) {
        if (tbl[i].id == id) {
            if (lang == ClientLang::En) {
                title = tbl[i].enTitle;
                desc = tbl[i].enDesc;
            } else {
                title = tbl[i].zhTitle;
                desc = tbl[i].zhDesc;
            }
            return;
        }
    }
}

template <size_t N>
inline bool MatchBiTitle(const BiText (&tbl)[N], ClientLang lang, const std::wstring& thKey, std::wstring& out) {
    for (size_t i = 0; i < N; ++i) {
        if (thKey == tbl[i].thTitle) {
            out = (lang == ClientLang::En) ? tbl[i].enTitle : tbl[i].zhTitle;
            return true;
        }
    }
    return false;
}

inline void TranslateMallItem(int mallId, std::wstring& title, std::wstring& desc) {
    ApplyBiTextById(kMallTexts, mallId, title, desc);
}

inline void TranslateCraftRecipe(int recipeId, std::wstring& title, std::wstring& desc) {
    ApplyBiTextById(kCraftTexts, recipeId, title, desc);
}

inline void TranslateVipPackage(int packageId, std::wstring& title, std::wstring& desc) {
    ApplyBiTextById(kVipTexts, packageId, title, desc);
}

inline void TranslateMission(int missionId, std::wstring& title, std::wstring& desc) {
    ApplyBiTextById(kMissionTexts, missionId, title, desc);
}

inline void TranslateLevelReward(int rewardId, std::wstring& title, std::wstring& desc) {
    ApplyBiTextById(kLevelTexts, rewardId, title, desc);
}

inline void TranslateTopupTier(int tierId, std::wstring& title, std::wstring& desc) {
    ApplyBiTextById(kTierTexts, tierId, title, desc);
}

inline void TranslateBossSchedule(int bossId, std::wstring& bossName, std::wstring& mapName, std::wstring& note) {
    ClientLang lang = GetClientLang();
    if (lang == ClientLang::Th) return;
    for (size_t i = 0; i < sizeof(kBossTexts) / sizeof(kBossTexts[0]); ++i) {
        if (kBossTexts[i].id == bossId) {
            if (lang == ClientLang::En) {
                bossName = kBossTexts[i].enName;
                mapName = kBossTexts[i].enMap;
                note = kBossTexts[i].enNote;
            } else {
                bossName = kBossTexts[i].zhName;
                mapName = kBossTexts[i].zhMap;
                note = kBossTexts[i].zhNote;
            }
            return;
        }
    }
}

inline void TranslateMaterialLabel(std::wstring& label) {
    ClientLang lang = GetClientLang();
    if (lang == ClientLang::Th) return;
    for (size_t i = 0; i < sizeof(kMatTexts) / sizeof(kMatTexts[0]); ++i) {
        if (label == kMatTexts[i].thLabel) {
            label = (lang == ClientLang::En) ? kMatTexts[i].enLabel : kMatTexts[i].zhLabel;
            return;
        }
    }
}

inline void TranslateInboxTitle(std::wstring& title) {
    ClientLang lang = GetClientLang();
    if (lang == ClientLang::Th || title.empty()) return;

    std::wstring prefix;
    std::wstring core = title;
    static const wchar_t* const kGiftTh = L"ของขวัญ: ";
    const size_t giftLen = 9;
    if (title.rfind(kGiftTh, 0) == 0) {
        prefix = (lang == ClientLang::En) ? L"Gift: " : L"礼物: ";
        core = title.substr(giftLen);
    }

    std::wstring replaced;
    if (MatchBiTitle(kMallTexts, lang, core, replaced) ||
        MatchBiTitle(kCraftTexts, lang, core, replaced) ||
        MatchBiTitle(kLevelTexts, lang, core, replaced) ||
        MatchBiTitle(kTierTexts, lang, core, replaced) ||
        MatchBiTitle(kMissionTexts, lang, core, replaced) ||
        MatchBiTitle(kVipTexts, lang, core, replaced)) {
        title = prefix + replaced;
    }
}

} // namespace nage::shop_i18n
