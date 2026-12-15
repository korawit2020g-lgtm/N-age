/* Generated from server-framing-oracle.json; original-opcode expectations. */
#ifndef NAGE9LAB_SERVER_FRAMING_ORACLE_H
#define NAGE9LAB_SERVER_FRAMING_ORACLE_H
#include <stdint.h>
#include <stddef.h>
typedef struct {uint32_t payload_size;uint32_t payload_offset;const char *payload_hex;} Nage9Lab_ServerFrameOracle;
typedef struct {const char *name;const char *input_hex;uint32_t capacity;uint32_t consumed;uint32_t payload_bytes;uint32_t count;const Nage9Lab_ServerFrameOracle *frames;const char *remaining_hex;} Nage9Lab_ServerFramingOracle;
static const Nage9Lab_ServerFrameOracle nage9lab_frames_4[]={{UINT32_C(3),UINT32_C(2),"414243"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_5[]={{UINT32_C(3),UINT32_C(2),"414243"},{UINT32_C(2),UINT32_C(7),"4445"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_6[]={{UINT32_C(3),UINT32_C(2),"414243"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_9[]={{UINT32_C(0),UINT32_C(2),""}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_11[]={{UINT32_C(3),UINT32_C(2),"414243"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_15[]={{UINT32_C(16),UINT32_C(2),"1691b3fdb31a409e321bc1aacba9bbc6"},{UINT32_C(3),UINT32_C(20),"14307f"},{UINT32_C(24),UINT32_C(25),"2b44a85107ed72455b2252ac9df7cbd2d1e91eb76febebc2"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_16[]={{UINT32_C(3),UINT32_C(2),"c91863"},{UINT32_C(9),UINT32_C(7),"30ec9de977e6b716d3"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_18[]={{UINT32_C(13),UINT32_C(2),"7c0375a91c88971d941b458b89"},{UINT32_C(9),UINT32_C(17),"677bbebe28cb260c56"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_19[]={{UINT32_C(12),UINT32_C(2),"27f81a15a518a957834c72d7"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_21[]={{UINT32_C(4),UINT32_C(2),"59483f26"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_22[]={{UINT32_C(18),UINT32_C(2),"50b4d33f4194cb4181d94efc26f954c235e8"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_24[]={{UINT32_C(13),UINT32_C(2),"86ec9f8281895b2c0b3498fb39"},{UINT32_C(0),UINT32_C(17),""}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_25[]={{UINT32_C(7),UINT32_C(2),"8d5b51950b52f0"},{UINT32_C(23),UINT32_C(11),"87693aa39cc98fa3a30ffa06f97b959978a8f16162dcfe"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_27[]={{UINT32_C(12),UINT32_C(2),"aae6a305240a6c1194620772"},{UINT32_C(16),UINT32_C(16),"969cfd3d66d4ebf447129ba500e4d1ad"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_29[]={{UINT32_C(5),UINT32_C(2),"efc4549659"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_31[]={{UINT32_C(0),UINT32_C(2),""},{UINT32_C(16),UINT32_C(4),"0fe1d39b04a5441f3674c365dac7a6a8"},{UINT32_C(17),UINT32_C(22),"579109cbb1695a1e96d48d1dc27f4bf92a"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_32[]={{UINT32_C(19),UINT32_C(2),"8afa7b1c82aef70adf31f00673b1d062e89658"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_33[]={{UINT32_C(24),UINT32_C(2),"6e5a21e9b67d7c889a7296be4c15b13c5f3bfaf155d08d04"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_34[]={{UINT32_C(10),UINT32_C(2),"f2a7e818ef89c7e927d1"},{UINT32_C(19),UINT32_C(14),"f2408cac0935227ac000e7bc81636719a0e505"},{UINT32_C(20),UINT32_C(35),"4c9109376048ed84a4fe0be5ec81c85e3b7dc028"},{UINT32_C(9),UINT32_C(57),"28ff2d37b53856a7ce"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_36[]={{UINT32_C(7),UINT32_C(2),"8a51a40c8c2822"},{UINT32_C(9),UINT32_C(11),"d6db815f0b9c00c82c"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_39[]={{UINT32_C(18),UINT32_C(2),"963445e8210b574ecd50bd61e657c9b3aaff"},{UINT32_C(11),UINT32_C(22),"ce20e63e5dd6fde4bf6baf"},{UINT32_C(11),UINT32_C(35),"8b8f56a970562cd881f879"},{UINT32_C(3),UINT32_C(48),"331af0"},{UINT32_C(20),UINT32_C(53),"6c98694370fbdeba665b12f3a7a32cdea95a86b3"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_40[]={{UINT32_C(17),UINT32_C(2),"6afb1dce23d5403a3cb3c2c69a6fd2102b"},{UINT32_C(11),UINT32_C(21),"3d491aaf569be9dc46a273"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_42[]={{UINT32_C(16),UINT32_C(2),"6a8609b7efbb4946f19f76d65c61bd59"},{UINT32_C(6),UINT32_C(20),"856e9a753438"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_43[]={{UINT32_C(17),UINT32_C(2),"1d531fd43a3e96cb9c00c71c2d58156b39"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_45[]={{UINT32_C(10),UINT32_C(2),"cf8d42152aff98c01172"},{UINT32_C(5),UINT32_C(14),"e590485def"},{UINT32_C(4),UINT32_C(21),"380e92a6"},{UINT32_C(18),UINT32_C(27),"6c6384841d3dfebfe7440e4ad85a0d4fd500"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_47[]={{UINT32_C(9),UINT32_C(2),"77ef36e77d1c8511f3"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_51[]={{UINT32_C(16),UINT32_C(2),"36b7f41e0570078a54cfd567118fc10b"},{UINT32_C(2),UINT32_C(20),"4bbb"},{UINT32_C(22),UINT32_C(24),"760b40dbdef50019533b2784758c06166c3017c9b9a1"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_52[]={{UINT32_C(7),UINT32_C(2),"64367a2078136d"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_53[]={{UINT32_C(22),UINT32_C(2),"2fcc822d81f73b25e8a078c205678393a73d2225301b"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_54[]={{UINT32_C(10),UINT32_C(2),"86bd78f84e787eea8520"},{UINT32_C(4),UINT32_C(14),"0a4c2304"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_55[]={{UINT32_C(24),UINT32_C(2),"102554b22cceb7abf893007d447318e6ea0fbc24e1ebe6de"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_56[]={{UINT32_C(6),UINT32_C(2),"fdaef0052497"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_58[]={{UINT32_C(24),UINT32_C(2),"1f56185bdd60db1af302c4e1d6a4813a401f466001211fcd"},{UINT32_C(11),UINT32_C(28),"dfa2246bf8c8e43ea84091"},{UINT32_C(0),UINT32_C(41),""}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_59[]={{UINT32_C(3),UINT32_C(2),"258096"},{UINT32_C(2),UINT32_C(7),"a5b4"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_60[]={{UINT32_C(1),UINT32_C(2),"d8"},{UINT32_C(1),UINT32_C(5),"a8"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_61[]={{UINT32_C(23),UINT32_C(2),"900d38ea16e19f1a7d324283f7407071562ea1583abdb5"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_62[]={{UINT32_C(13),UINT32_C(2),"d1a296fe8bcded2e6f2bce02be"},{UINT32_C(20),UINT32_C(17),"607b7182a861e661e5fbd21bcab74d8719b7b269"},{UINT32_C(6),UINT32_C(39),"c20af8eba437"},{UINT32_C(8),UINT32_C(47),"e89a2c99a621963f"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_64[]={{UINT32_C(4),UINT32_C(2),"2b2307b6"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_65[]={{UINT32_C(18),UINT32_C(2),"ae930b4d1f0c6746b3f4c7d36fd5140f312d"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_66[]={{UINT32_C(7),UINT32_C(2),"068714f7113512"},{UINT32_C(12),UINT32_C(11),"fd83617e70fef2f04e881083"},{UINT32_C(1),UINT32_C(25),"1b"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_69[]={{UINT32_C(20),UINT32_C(2),"52b9df04eced1dca53fae9f58560603bae2f6da7"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_70[]={{UINT32_C(14),UINT32_C(2),"6858299f03a8edc77437026b8cea"}};
static const Nage9Lab_ServerFrameOracle nage9lab_frames_72[]={{UINT32_C(9),UINT32_C(2),"0bd2484ee1ce62f4cc"},{UINT32_C(10),UINT32_C(13),"3cb5f3628437eca82295"}};
static const Nage9Lab_ServerFramingOracle nage9lab_server_framing_oracles[] = {
    {"empty","",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,""},
    {"single_header_byte","03",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"03"},
    {"header_without_payload","0300",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0300"},
    {"incomplete_payload","05004142",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"05004142"},
    {"one_packet","0300414243",UINT32_C(4),UINT32_C(5),UINT32_C(3),UINT32_C(1),nage9lab_frames_4,""},
    {"two_packets_unaligned_second_header","030041424302004445",UINT32_C(4),UINT32_C(9),UINT32_C(5),UINT32_C(2),nage9lab_frames_5,""},
    {"capacity_limit","030041424302004445",UINT32_C(1),UINT32_C(5),UINT32_C(3),UINT32_C(1),nage9lab_frames_6,"02004445"},
    {"no_output_capacity","0300414243",UINT32_C(0),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0300414243"},
    {"zero_payload_header_only","0000",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0000"},
    {"zero_payload_with_following_byte","000058",UINT32_C(4),UINT32_C(2),UINT32_C(0),UINT32_C(1),nage9lab_frames_9,"58"},
    {"maximum_prefix_incomplete","ffff58",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"ffff58"},
    {"partial_receive_accounting","0300414243",UINT32_C(4),UINT32_C(5),UINT32_C(3),UINT32_C(1),nage9lab_frames_11,""},
    {"deterministic_stream_0","08000024dba7",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"08000024dba7"},
    {"deterministic_stream_1","11003d",UINT32_C(0),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"11003d"},
    {"deterministic_stream_2","110057ba75",UINT32_C(0),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"110057ba75"},
    {"deterministic_stream_3","10001691b3fdb31a409e321bc1aacba9bbc6030014307f18002b44a85107ed72455b2252ac9df7cbd2d1e91eb76febebc208",UINT32_C(5),UINT32_C(49),UINT32_C(43),UINT32_C(3),nage9lab_frames_15,"08"},
    {"deterministic_stream_4","0300c91863090030ec9de977e6b716d3",UINT32_C(3),UINT32_C(16),UINT32_C(12),UINT32_C(2),nage9lab_frames_16,""},
    {"deterministic_stream_5","1800a05912decccc622533d6cb31ec140dc6",UINT32_C(5),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"1800a05912decccc622533d6cb31ec140dc6"},
    {"deterministic_stream_6","0d007c0375a91c88971d941b458b890900677bbebe28cb260c56180021293f61f4728dfecf79b70874713e3b25",UINT32_C(5),UINT32_C(26),UINT32_C(22),UINT32_C(2),nage9lab_frames_18,"180021293f61f4728dfecf79b70874713e3b25"},
    {"deterministic_stream_7","0c0027f81a15a518a957834c72d714004950f44847dc",UINT32_C(5),UINT32_C(14),UINT32_C(12),UINT32_C(1),nage9lab_frames_19,"14004950f44847dc"},
    {"deterministic_stream_8","0500bc7f66",UINT32_C(3),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0500bc7f66"},
    {"deterministic_stream_9","040059483f261400bdb0d3b0c1a60418ac307d4d2660070905d609a50c00823876f7db89e58524377f9309003a5e5213591cc5fafd180048a078310742c72214e37d7b56261973c7e70c48dbbcfd1c15006462cabe93431e16357dcc9035b687e6b5dcfec5b618007f7d46b4b6e5dfae7d",UINT32_C(1),UINT32_C(6),UINT32_C(4),UINT32_C(1),nage9lab_frames_21,"1400bdb0d3b0c1a60418ac307d4d2660070905d609a50c00823876f7db89e58524377f9309003a5e5213591cc5fafd180048a078310742c72214e37d7b56261973c7e70c48dbbcfd1c15006462cabe93431e16357dcc9035b687e6b5dcfec5b618007f7d46b4b6e5dfae7d"},
    {"deterministic_stream_10","120050b4d33f4194cb4181d94efc26f954c235e8080044dca46f974d",UINT32_C(5),UINT32_C(20),UINT32_C(18),UINT32_C(1),nage9lab_frames_22,"080044dca46f974d"},
    {"deterministic_stream_11","0a0072b5b2e8d90fa11c",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0a0072b5b2e8d90fa11c"},
    {"deterministic_stream_12","0d0086ec9f8281895b2c0b3498fb3900000d00a641083554e1b980a1d3205a",UINT32_C(4),UINT32_C(17),UINT32_C(13),UINT32_C(2),nage9lab_frames_24,"0d00a641083554e1b980a1d3205a"},
    {"deterministic_stream_13","07008d5b51950b52f0170087693aa39cc98fa3a30ffa06f97b959978a8f16162dcfe14006a491bf20c",UINT32_C(5),UINT32_C(34),UINT32_C(30),UINT32_C(2),nage9lab_frames_25,"14006a491bf20c"},
    {"deterministic_stream_14","110039cbd62db0d1",UINT32_C(3),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"110039cbd62db0d1"},
    {"deterministic_stream_15","0c00aae6a305240a6c11946207721000969cfd3d66d4ebf447129ba500e4d1ad09005a834c9081b907c6",UINT32_C(5),UINT32_C(32),UINT32_C(28),UINT32_C(2),nage9lab_frames_27,"09005a834c9081b907c6"},
    {"deterministic_stream_16","01",UINT32_C(2),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"01"},
    {"deterministic_stream_17","0500efc45496591400d0c8b57fbfdec6f2d20a59bf53e1da748aa81e6311002fe2456f88d36ae137cb0a4ce1b04d12940400437bb1880900179d57bcff261dacb01200e99705629ec2fba0135249",UINT32_C(1),UINT32_C(7),UINT32_C(5),UINT32_C(1),nage9lab_frames_29,"1400d0c8b57fbfdec6f2d20a59bf53e1da748aa81e6311002fe2456f88d36ae137cb0a4ce1b04d12940400437bb1880900179d57bcff261dacb01200e99705629ec2fba0135249"},
    {"deterministic_stream_18","18000f04b7f17097a7668988b5b141471047295010",UINT32_C(2),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"18000f04b7f17097a7668988b5b141471047295010"},
    {"deterministic_stream_19","000010000fe1d39b04a5441f3674c365dac7a6a81100579109cbb1695a1e96d48d1dc27f4bf92a1700bcbdb10ca56d676ea35f614febbd6fe7cc1a383e4bd31412009ca9",UINT32_C(3),UINT32_C(39),UINT32_C(33),UINT32_C(3),nage9lab_frames_31,"1700bcbdb10ca56d676ea35f614febbd6fe7cc1a383e4bd31412009ca9"},
    {"deterministic_stream_20","13008afa7b1c82aef70adf31f00673b1d062e8965802007d",UINT32_C(1),UINT32_C(21),UINT32_C(19),UINT32_C(1),nage9lab_frames_32,"02007d"},
    {"deterministic_stream_21","18006e5a21e9b67d7c889a7296be4c15b13c5f3bfaf155d08d040300",UINT32_C(5),UINT32_C(26),UINT32_C(24),UINT32_C(1),nage9lab_frames_33,"0300"},
    {"deterministic_stream_22","0a00f2a7e818ef89c7e927d11300f2408cac0935227ac000e7bc81636719a0e50514004c9109376048ed84a4fe0be5ec81c85e3b7dc028090028ff2d37b53856a7ce",UINT32_C(6),UINT32_C(66),UINT32_C(58),UINT32_C(4),nage9lab_frames_34,""},
    {"deterministic_stream_23","17006e8140d6342776",UINT32_C(3),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"17006e8140d6342776"},
    {"deterministic_stream_24","07008a51a40c8c28220900d6db815f0b9c00c82c180021d35a8979d5",UINT32_C(4),UINT32_C(20),UINT32_C(16),UINT32_C(2),nage9lab_frames_36,"180021d35a8979d5"},
    {"deterministic_stream_25","0b00",UINT32_C(6),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0b00"},
    {"deterministic_stream_26","0c00f3",UINT32_C(5),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0c00f3"},
    {"deterministic_stream_27","1200963445e8210b574ecd50bd61e657c9b3aaff0b00ce20e63e5dd6fde4bf6baf0b008b8f56a970562cd881f8790300331af014006c98694370fbdeba665b12f3a7a32cdea95a86b3",UINT32_C(5),UINT32_C(73),UINT32_C(63),UINT32_C(5),nage9lab_frames_39,""},
    {"deterministic_stream_28","11006afb1dce23d5403a3cb3c2c69a6fd2102b0b003d491aaf569be9dc46a27303002830f106",UINT32_C(2),UINT32_C(32),UINT32_C(28),UINT32_C(2),nage9lab_frames_40,"03002830f106"},
    {"deterministic_stream_29","0b009912f11f3020cf23",UINT32_C(3),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0b009912f11f3020cf23"},
    {"deterministic_stream_30","10006a8609b7efbb4946f19f76d65c61bd590600856e9a7534381800bc7ed0",UINT32_C(2),UINT32_C(26),UINT32_C(22),UINT32_C(2),nage9lab_frames_42,"1800bc7ed0"},
    {"deterministic_stream_31","11001d531fd43a3e96cb9c00c71c2d58156b3903000942231700f9fcddd8fe8a686d0d745915cf9c24",UINT32_C(1),UINT32_C(19),UINT32_C(17),UINT32_C(1),nage9lab_frames_43,"03000942231700f9fcddd8fe8a686d0d745915cf9c24"},
    {"deterministic_stream_32","170005ef86781d790c57",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"170005ef86781d790c57"},
    {"deterministic_stream_33","0a00cf8d42152aff98c011720500e590485def0400380e92a612006c6384841d3dfebfe7440e4ad85a0d4fd5001800c0282c066b318dc1228aaa78066eee060401363b",UINT32_C(5),UINT32_C(45),UINT32_C(37),UINT32_C(4),nage9lab_frames_45,"1800c0282c066b318dc1228aaa78066eee060401363b"},
    {"deterministic_stream_34","01",UINT32_C(3),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"01"},
    {"deterministic_stream_35","090077ef36e77d1c8511f31100baad4d15d6d6043a8ea71b010f687e4c1a0c006ade4c581eae21f2d8e47c840e002b88c629f2a606283ff6",UINT32_C(1),UINT32_C(11),UINT32_C(9),UINT32_C(1),nage9lab_frames_47,"1100baad4d15d6d6043a8ea71b010f687e4c1a0c006ade4c581eae21f2d8e47c840e002b88c629f2a606283ff6"},
    {"deterministic_stream_36","14001ee47e",UINT32_C(2),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"14001ee47e"},
    {"deterministic_stream_37","0e0031a2e68d2b5445935b79b3510d",UINT32_C(6),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0e0031a2e68d2b5445935b79b3510d"},
    {"deterministic_stream_38","",UINT32_C(6),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,""},
    {"deterministic_stream_39","100036b7f41e0570078a54cfd567118fc10b02004bbb1600760b40dbdef50019533b2784758c06166c3017c9b9a10a00a1962a6c24ad770be8",UINT32_C(4),UINT32_C(46),UINT32_C(40),UINT32_C(3),nage9lab_frames_51,"0a00a1962a6c24ad770be8"},
    {"deterministic_stream_40","070064367a2078136d0c",UINT32_C(4),UINT32_C(9),UINT32_C(7),UINT32_C(1),nage9lab_frames_52,"0c"},
    {"deterministic_stream_41","16002fcc822d81f73b25e8a078c205678393a73d2225301b0400e733",UINT32_C(1),UINT32_C(24),UINT32_C(22),UINT32_C(1),nage9lab_frames_53,"0400e733"},
    {"deterministic_stream_42","0a0086bd78f84e787eea852004000a4c230411006c3ac4df48d9cfe07833b4b0",UINT32_C(2),UINT32_C(18),UINT32_C(14),UINT32_C(2),nage9lab_frames_54,"11006c3ac4df48d9cfe07833b4b0"},
    {"deterministic_stream_43","1800102554b22cceb7abf893007d447318e6ea0fbc24e1ebe6de03000fb7",UINT32_C(4),UINT32_C(26),UINT32_C(24),UINT32_C(1),nage9lab_frames_55,"03000fb7"},
    {"deterministic_stream_44","0600fdaef005249714",UINT32_C(3),UINT32_C(8),UINT32_C(6),UINT32_C(1),nage9lab_frames_56,"14"},
    {"deterministic_stream_45","0900d429337fae69fa148800001800dbc21614d4dfb0",UINT32_C(0),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0900d429337fae69fa148800001800dbc21614d4dfb0"},
    {"deterministic_stream_46","18001f56185bdd60db1af302c4e1d6a4813a401f466001211fcd0b00dfa2246bf8c8e43ea84091000010007b1d971e",UINT32_C(5),UINT32_C(41),UINT32_C(35),UINT32_C(3),nage9lab_frames_58,"10007b1d971e"},
    {"deterministic_stream_47","03002580960200a5b409",UINT32_C(6),UINT32_C(9),UINT32_C(5),UINT32_C(2),nage9lab_frames_59,"09"},
    {"deterministic_stream_48","0100d80100a80800ab0484e4ee45d7",UINT32_C(3),UINT32_C(6),UINT32_C(2),UINT32_C(2),nage9lab_frames_60,"0800ab0484e4ee45d7"},
    {"deterministic_stream_49","1700900d38ea16e19f1a7d324283f7407071562ea1583abdb51400001768ec9cb9befb2f967345aa94",UINT32_C(2),UINT32_C(25),UINT32_C(23),UINT32_C(1),nage9lab_frames_61,"1400001768ec9cb9befb2f967345aa94"},
    {"deterministic_stream_50","0d00d1a296fe8bcded2e6f2bce02be1400607b7182a861e661e5fbd21bcab74d8719b7b2690600c20af8eba4370800e89a2c99a621963f16007b78b616687da87fcf56e974f9c3e8522072450f",UINT32_C(6),UINT32_C(55),UINT32_C(47),UINT32_C(4),nage9lab_frames_62,"16007b78b616687da87fcf56e974f9c3e8522072450f"},
    {"deterministic_stream_51","09",UINT32_C(5),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"09"},
    {"deterministic_stream_52","04002b2307b61000c74798353f5b92c3730b26e9371b",UINT32_C(4),UINT32_C(6),UINT32_C(4),UINT32_C(1),nage9lab_frames_64,"1000c74798353f5b92c3730b26e9371b"},
    {"deterministic_stream_53","1200ae930b4d1f0c6746b3f4c7d36fd5140f312d01003a1200145e03b45c05433810034e",UINT32_C(1),UINT32_C(20),UINT32_C(18),UINT32_C(1),nage9lab_frames_65,"01003a1200145e03b45c05433810034e"},
    {"deterministic_stream_54","0700068714f71135120c00fd83617e70fef2f04e88108301001b0c003185b004ce666176a1",UINT32_C(3),UINT32_C(26),UINT32_C(20),UINT32_C(3),nage9lab_frames_66,"0c003185b004ce666176a1"},
    {"deterministic_stream_55","16002691231343f66f0f441ab57facd1ae3cabbf380e19310e00d8dc29ff8006e929ae7541d0c416",UINT32_C(0),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"16002691231343f66f0f441ab57facd1ae3cabbf380e19310e00d8dc29ff8006e929ae7541d0c416"},
    {"deterministic_stream_56","1400a826e5e7bd062ec4",UINT32_C(5),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"1400a826e5e7bd062ec4"},
    {"deterministic_stream_57","140052b9df04eced1dca53fae9f58560603bae2f6da70100ba0e0035059ac16a38929c64d4ec7d5add130058cc6cc6435cb5f6108264",UINT32_C(1),UINT32_C(22),UINT32_C(20),UINT32_C(1),nage9lab_frames_69,"0100ba0e0035059ac16a38929c64d4ec7d5add130058cc6cc6435cb5f6108264"},
    {"deterministic_stream_58","0e006858299f03a8edc77437026b8cea0800fc3054b551",UINT32_C(2),UINT32_C(16),UINT32_C(14),UINT32_C(1),nage9lab_frames_70,"0800fc3054b551"},
    {"deterministic_stream_59","080078f419a6c2d7d3",UINT32_C(3),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"080078f419a6c2d7d3"},
    {"deterministic_stream_60","09000bd2484ee1ce62f4cc0a003cb5f3628437eca8229518002460636f8c5b557907e2f47b169a03cc96f52e9a8eb629dd16002c0f",UINT32_C(2),UINT32_C(23),UINT32_C(19),UINT32_C(2),nage9lab_frames_72,"18002460636f8c5b557907e2f47b169a03cc96f52e9a8eb629dd16002c0f"},
    {"deterministic_stream_61","1500",UINT32_C(4),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"1500"},
    {"deterministic_stream_62","0f003de24a8a469ecdfae469f379d9ca8d020098ef180074132a79bcdcc0c152f888732439574f241237a17d5c5e431600048c9764a3fa5b7daf67da",UINT32_C(0),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0f003de24a8a469ecdfae469f379d9ca8d020098ef180074132a79bcdcc0c152f888732439574f241237a17d5c5e431600048c9764a3fa5b7daf67da"},
    {"deterministic_stream_63","0f00a6c4e98a6b4f45c9731e3840",UINT32_C(2),UINT32_C(0),UINT32_C(0),UINT32_C(0),NULL,"0f00a6c4e98a6b4f45c9731e3840"},
};
#define NAGE9LAB_SERVER_FRAMING_ORACLE_COUNT (sizeof(nage9lab_server_framing_oracles)/sizeof(nage9lab_server_framing_oracles[0]))
#endif
