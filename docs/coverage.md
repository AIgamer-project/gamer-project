# 覆盖率 / 缺口报告

> 由 `python maa-alas/coverage.py --markdown docs/coverage.md` 生成，只读统计，不连设备。

## 总览

| 指标 | 值 |
| --- | --- |
| 分类页覆盖 | 33 / 53 |
| 未覆盖页 | 20 |
| missing_task（可达但无任务） | 11 |
| unreachable（图中无路径，不计失败） | 9 |
| proposals | 35 |
| compiled | 31 |
| 未编译 | 4 |
| compiled 但 support<3 | 0 |
| 阻断问题 | 11 |

## 未编译任务

| 任务 | support | contradict | 原因 |
| --- | --- | --- | --- |
| `TASK_COMMISSION_CLAIM` | 0 | 6 | contradict=6 > 0; support=0 < 3 |
| `TASK_MAIL_CLAIM_ALL` | 0 | 0 | support=0 < 3; success_outcome 缺失或非法: None; 禁词/邮件阻塞: TASK_MAIL_CLAIM_ALL |
| `TASK_MISSION_CLAIM` | 0 | 1 | contradict=1 > 0; support=0 < 3 |
| `TASK_WEEKLY_CLAIM` | 1 | 0 | support=1 < 3 |

## compiled 缺口

无。

## 页面覆盖明细

| 页面 | 状态 | labels | edges | 证据 |
| --- | --- | --- | --- | --- |
| `page_academy` | covered | 4 | 4 | yes |
| `page_archives` | covered | 3 | 2 | yes |
| `page_battle_pass` | covered | 3 | 2 | yes |
| `page_build` | covered | 3 | 3 | yes |
| `page_campaign` | covered | 4 | 6 | yes |
| `page_campaign_menu` | covered | 4 | 17 | yes |
| `page_channel` | unreachable | 0 | 1 | no |
| `page_coalition` | unreachable | 0 | 3 | no |
| `page_commission` | covered | 0 | 3 | no |
| `page_daily` | covered | 3 | 3 | yes |
| `page_dock` | covered | 3 | 3 | yes |
| `page_dorm` | covered | 3 | 2 | yes |
| `page_dormmenu` | covered | 4 | 8 | yes |
| `page_event` | unreachable | 0 | 4 | no |
| `page_event_list` | covered | 3 | 3 | yes |
| `page_exercise` | covered | 3 | 6 | yes |
| `page_exercise_prepare` | covered | 3 | 1 | yes |
| `page_fleet` | covered | 3 | 3 | yes |
| `page_game_room` | covered | 3 | 2 | yes |
| `page_guild` | covered | 3 | 3 | yes |
| `page_hospital` | unreachable | 0 | 2 | no |
| `page_island` | covered | 7 | 11 | yes |
| `page_island_manage` | missing_task | 0 | 2 | no |
| `page_island_map` | missing_task | 0 | 2 | no |
| `page_island_order` | missing_task | 0 | 2 | no |
| `page_island_phone` | covered | 4 | 11 | yes |
| `page_island_season` | missing_task | 0 | 2 | no |
| `page_island_shop` | missing_task | 0 | 2 | no |
| `page_island_storage` | missing_task | 0 | 2 | no |
| `page_island_technology` | missing_task | 0 | 2 | no |
| `page_island_transport` | missing_task | 0 | 2 | no |
| `page_mail` | covered | 4 | 3 | yes |
| `page_main` | missing_task | 0 | 54 | no |
| `page_main_white` | covered | 5 | 13 | yes |
| `page_meowfficer` | covered | 3 | 2 | yes |
| `page_meta` | covered | 3 | 2 | yes |
| `page_mission` | covered | 3 | 3 | yes |
| `page_munitions` | covered | 0 | 2 | no |
| `page_os` | covered | 3 | 2 | yes |
| `page_private_quarters` | covered | 4 | 2 | yes |
| `page_raid` | unreachable | 0 | 3 | no |
| `page_research` | covered | 3 | 2 | yes |
| `page_reshmenu` | covered | 3 | 6 | yes |
| `page_reward` | covered | 5 | 8 | yes |
| `page_rpg_city` | unreachable | 0 | 2 | no |
| `page_rpg_stage` | unreachable | 0 | 6 | no |
| `page_rpg_story` | unreachable | 0 | 4 | no |
| `page_shipyard` | covered | 5 | 2 | yes |
| `page_shop` | missing_task | 3 | 4 | yes |
| `page_sp` | unreachable | 0 | 4 | no |
| `page_storage` | covered | 3 | 3 | yes |
| `page_supply_pack` | missing_task | 0 | 2 | no |
| `page_tactical` | covered | 3 | 3 | yes |

## 证据新鲜度

| 任务 | compiled | support | 最近 episode | 最老证据 |
| --- | --- | --- | --- | --- |
| `TASK_ACADEMY_OPEN` | yes | 3 | 20261114_171121 | 20261114_171108 |
| `TASK_ARCHIVES_OPEN` | yes | 3 | 20261114_171053 | 20261114_171030 |
| `TASK_BATTLEPASS_OPEN` | yes | 3 | 20261114_172747 | 20261114_172727 |
| `TASK_BUILD_OPEN` | yes | 3 | 20261114_170629 | 20261114_170616 |
| `TASK_CAMPAIGN_OPEN` | yes | 3 | 20261114_173540 | 20261114_173519 |
| `TASK_COMMISSION_CLAIM` | no | 0 | - | - |
| `TASK_COMMISSION_OPEN` | yes | 4 | 20261114_115041 | 20261114_113220 |
| `TASK_DAILY_OPEN` | yes | 4 | 20261114_115108 | 20261114_113714 |
| `TASK_DOCK_OPEN` | yes | 3 | 20261114_170313 | 20261114_170302 |
| `TASK_DORMMENU_OPEN` | yes | 3 | 20261114_170606 | 20261114_170552 |
| `TASK_DORM_OPEN` | yes | 4 | 20261114_115056 | 20261114_113300 |
| `TASK_EVENTLIST_OPEN` | yes | 3 | 20261114_170808 | 20261114_170753 |
| `TASK_EXERCISE_OPEN` | yes | 3 | 20261114_173614 | 20261114_173554 |
| `TASK_EXERCISE_PREPARE` | yes | 10 | 20261113_235251 | 20261113_234954 |
| `TASK_FLEET_OPEN` | yes | 3 | 20261114_170543 | 20261114_170532 |
| `TASK_GAMEROOM_OPEN` | yes | 3 | 20261114_173401 | 20261114_173336 |
| `TASK_GUILD_OPEN` | yes | 3 | 20261114_170828 | 20261114_170817 |
| `TASK_ISLAND_OPEN` | yes | 3 | 20261114_173727 | 20261114_173628 |
| `TASK_ISLAND_PHONE` | yes | 12 | 20261114_120537 | 20261114_114600 |
| `TASK_MAIL_CLAIM_ALL` | no | 0 | - | - |
| `TASK_MEOWFFICER_OPEN` | yes | 3 | 20261114_171437 | 20261114_171409 |
| `TASK_META_OPEN` | yes | 3 | 20261114_173818 | 20261114_173757 |
| `TASK_MISSION_CLAIM` | no | 0 | - | - |
| `TASK_MISSION_OPEN` | yes | 3 | 20261114_170333 | 20261114_170322 |
| `TASK_MUNITIONS_OPEN` | yes | 3 | 20261114_173937 | 20261114_173853 |
| `TASK_OS_OPEN` | yes | 4 | 20261114_173130 | 20261114_171448 |
| `TASK_PRIVATEQUARTERS_OPEN` | yes | 3 | 20261114_173844 | 20261114_173833 |
| `TASK_RESEARCH_OPEN` | yes | 3 | 20261114_171153 | 20261114_171132 |
| `TASK_RESHMENU_OPEN` | yes | 3 | 20261114_170849 | 20261114_170837 |
| `TASK_REWARD_OPEN` | yes | 3 | 20261114_170521 | 20261114_170508 |
| `TASK_SHIPYARD_OPEN` | yes | 3 | 20261114_172701 | 20261114_172637 |
| `TASK_SORTIE_ENTRY` | yes | 3 | 20261114_154155 | 20261114_154144 |
| `TASK_STORAGE_OPEN` | yes | 3 | 20261114_170910 | 20261114_170859 |
| `TASK_TACTICAL_OPEN` | yes | 3 | 20261114_172940 | 20261114_172917 |
| `TASK_WEEKLY_CLAIM` | no | 1 | 20261114_164133 | 20261114_164133 |

## 阻断问题

- 页面可达但无任务覆盖: page_island_manage
- 页面可达但无任务覆盖: page_island_map
- 页面可达但无任务覆盖: page_island_order
- 页面可达但无任务覆盖: page_island_season
- 页面可达但无任务覆盖: page_island_shop
- 页面可达但无任务覆盖: page_island_storage
- 页面可达但无任务覆盖: page_island_technology
- 页面可达但无任务覆盖: page_island_transport
- 页面可达但无任务覆盖: page_main
- 页面可达但无任务覆盖: page_shop
- 页面可达但无任务覆盖: page_supply_pack
