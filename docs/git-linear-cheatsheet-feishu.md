# Git / GitHub / Linear 速查表（新人版）

面向第一次用 git/GitHub/Linear 的同学，命令行和 VSCode 图形界面两种方式都讲。命令保留英文，讲解用中文。

看不懂时记住一句话：**先看现状（命令行 `git status` / VSCode 源代码管理面板），再决定下一步。**

> 本团队分支约定（务必先读第 4 节）：`main` 是稳定发布分支；`dev` 是日常集成分支。所有功能分支都从 `dev` 切出、通过 Pull Request 合回 `dev`。**每天开工前先更新 `dev`。**

---

## 0. 先搞懂几个概念

| 名词 | 一句话解释 |
|------|------------|
| Git | 装在你电脑上的版本控制工具，记录代码每一次改动。本地运行，不联网也能用。 |
| GitHub | 放在云端的 git 仓库托管平台，团队在上面共享代码、做 Code Review。 |
| Repository（repo，仓库） | 一个项目的全部代码 + 完整历史。分本地仓库（你电脑上）和远程仓库（GitHub 上，通常叫 origin）。 |
| Commit（提交） | 一次改动的快照，带一句说明。是历史里的一个"存档点"。 |
| Branch（分支） | 一条独立的开发线。你在自己的分支上改东西，不影响别人。 |
| main（主分支） | 稳定发布主干，只接受经过验证的代码。不要直接往上提交。 |
| dev（集成分支） | 日常开发汇集地。功能分支从这里切出、PR 合回这里。 |
| Remote（远程） | 远程仓库的别名，默认叫 origin，指向 GitHub 上那份。 |
| Pull Request（PR） | 在 GitHub 上发起的"请把我的分支合进 dev"的请求，供他人 Review。 |
| Linear | 任务/issue 管理工具。你的活儿（要做什么）写在 Linear，代码（怎么做的）放在 GitHub。 |

心智模型：工作目录（你正在编辑的文件）→ `git add` → 暂存区（staging）→ `git commit` → 本地仓库 → `git push` → 远程仓库（GitHub）。

```
工作目录 --git add--> 暂存区 --git commit--> 本地仓库 --git push--> GitHub(origin)
GitHub(origin) --git pull / fetch--> 本地仓库
```

---

## 1. 安装指南（Windows）

按顺序装好下面几个，点链接下载安装包，基本一路「下一步」即可：

- Git for Windows（必装，含命令行 Git Bash）：https://git-scm.com/download/win
- Visual Studio Code（推荐，图形化操作 Git）：https://code.visualstudio.com/download
- Linear 桌面客户端（任务管理）：https://linear.app/download
- GitHub Desktop（可选，纯图形化 Git 客户端，新手友好）：https://desktop.github.com
- GitHub CLI（可选，命令行开 PR 用）：https://cli.github.com

安装 Git for Windows 时的几个选项，新手按默认即可；如果问到默认编辑器，建议选「Visual Studio Code」。装完打开「Git Bash」或 VSCode 内置终端，输入 `git --version` 能看到版本号就成功了。

VSCode 装好后，建议在扩展市场（`Ctrl+Shift+X`）再装两个官方扩展：

- GitHub Pull Requests（在 VSCode 里直接开/看 PR）
- GitLens（更清楚地看每行代码是谁、何时改的）

---

## 2. 一次性配置（装好后只做一次）

在 Git Bash 或 VSCode 终端里执行：

```bash
# 设置身份（每次 commit 都会带上）
git config --global user.name  "Your Name"
git config --global user.email "you@example.com"

# 合理的默认行为
git config --global init.defaultBranch main
git config --global pull.rebase false   # pull 时用 merge（新手更直观）

# 可选：登录 GitHub CLI，方便开 PR
gh auth login                            # 按提示用浏览器登录授权
```

认证方式二选一：

- HTTPS（最简单）：clone 时用 `https://...` 地址，第一次 push 会弹窗让你登录 GitHub。
- SSH：生成密钥 `ssh-keygen -t ed25519 -C "you@example.com"`，把 `~/.ssh/id_ed25519.pub` 内容贴到 GitHub → Settings → SSH keys。

---

## 3. 拿到代码（每个项目做一次）

命令行：

```bash
git clone <仓库地址>          # 把远程仓库下载到本地，自动建好 origin
cd <仓库目录>
git checkout dev             # 切到日常集成分支
git pull                     # 更新到最新
```

VSCode：按 `Ctrl+Shift+P` 打开命令面板，输入 `Git: Clone`，粘贴仓库地址，选一个本地文件夹即可。

---

## 4. 分支策略与每日习惯（最重要，先读）

本团队采用 `main` / `dev` / 功能分支三层结构：

| 分支 | 谁动它 | 怎么动 |
|------|--------|--------|
| main | 维护者 | 只在发布时从 dev 合入，普通成员不直接碰。 |
| dev | 所有人（通过 PR） | 日常集成分支，功能分支都合到这里。 |
| 功能分支 | 你自己 | 从最新 dev 切出，做完提 PR 合回 dev。 |

每日好习惯（务必养成）：

1. 每天开工第一件事：更新本地 dev（`git checkout dev` → `git pull`）。
2. 开新任务时，永远从最新的 dev 切分支，别从旧分支或别人的分支切。
3. 如果你的功能分支做了好几天，期间 dev 会被别人更新——定期把最新 dev 合进你的分支（见第 10 节），减少最后合并时的大冲突。
4. 一个任务一条分支、一条分支一个 PR，做完尽快合，别让分支拖太久。

---

## 5. 标准日常工作流（命令行版，背下来够用 90%）

```bash
# 1) 开工前，先把 dev 更新到最新
git checkout dev
git pull

# 2) 从最新的 dev 开一条自己的分支
git checkout -b feat/short-description    # 命名规范见第 7 节

# 3) 改代码……然后看看动了哪些
git status
git diff                                  # 看具体改了什么内容

# 4) 把改动加入暂存区
git add <文件>                            # 加指定文件
git add .                                 # 加当前目录下全部改动

# 5) 提交（写清楚做了什么）
git commit -m "feat: 一句话说明这次改了什么"

# 6) 推到 GitHub（第一次推新分支要带 -u）
git push -u origin feat/short-description
# 之后同一分支再推，直接：
git push

# 7) 在 GitHub 上发起 Pull Request，目标分支选 dev（见第 11 节）
```

---

## 6. VSCode 图形化 Git 详细指南（不想敲命令的看这里）

VSCode 左侧第三个图标就是「源代码管理（Source Control）」面板，快捷键 `Ctrl+Shift+G`。下面把日常动作逐个对应到界面操作。

看改动：你改过的文件会在源代码管理面板里列出来；编辑器行号左侧的颜色条（蓝=改、绿=新增、红=删）标出具体改了哪些行。点文件名能打开「左旧右新」的对比视图。

切换 / 新建分支：看 VSCode 最左下角状态栏，会显示当前分支名（带一个分叉图标）。点它会从顶部弹出列表，可以选已有分支切换，或选「+ Create new branch」新建分支。开工时记得先切到 dev、点状态栏旁的同步按钮拉最新，再新建功能分支。

暂存与提交：

1. 在源代码管理面板，把鼠标移到文件上，点文件右侧的「+」号就是 `git add`（暂存）。点面板标题栏的「+」可一次暂存全部。
2. 在顶部消息框里写提交说明（如 `feat: ...`）。
3. 按 `Ctrl+Enter` 或点上方的「✓ Commit」按钮完成提交。

推送 / 拉取：提交后，标题栏「···」菜单或状态栏的「同步更改（Sync Changes）」按钮 = 先 pull 再 push。第一次推新分支会提示「Publish Branch（发布分支）」，点它即可。

更新 dev：每天开工切到 dev 分支后，点状态栏的同步/刷新按钮（或「···」→ Pull）就能拉到最新。

解决冲突：合并出现冲突时，冲突文件会被标红。点开文件，VSCode 提供「合并编辑器（Merge Editor）」，每段冲突上方有按钮：Accept Current（用我的）、Accept Incoming（用对方的）、Accept Both（都留）。选完保存，回到源代码管理面板暂存该文件、再提交即可。拿不准就问人，别乱选。

发起 PR：装了「GitHub Pull Requests」扩展后，推送分支后 VSCode 右下角会弹出「Create Pull Request」提示，点开后**把目标分支（base）选成 dev**，填标题说明，点 Create 即可——全程不用开浏览器。

> 提示：图形界面和命令行操作的是同一个仓库，可以混着用。新手建议先用 VSCode 界面理解每一步在做什么，再慢慢上手命令行。

---

## 7. Branch（分支）

```bash
git branch                       # 列出本地分支，* 标记当前所在
git branch -a                    # 连远程分支一起列
git checkout -b <name>           # 新建并切换到该分支（最常用）
git switch -c <name>             # 同上的新写法（git 2.23+）
git checkout <name>              # 切到已存在的分支
git switch <name>                # 同上的新写法
git branch -d <name>             # 删除已合并的本地分支
git branch -D <name>             # 强制删除（未合并也删，慎用）
git push origin --delete <name>  # 删除远程分支
```

分支命名规范（建议团队统一）：

| 类型 | 前缀 | 例子 |
|------|------|------|
| 新功能 | feat/ | feat/can-overcurrent-test |
| 修 bug | fix/ | fix/uart-parse-crash |
| 文档 | docs/ | docs/git-cheatsheet |
| 重构 | refactor/ | refactor/motor-ctrl |

用 Linear 时，直接复制 Linear issue 提供的分支名最省事（见第 12 节）。

---

## 8. checkout / switch（切换 & 还原）

```bash
git switch <branch>              # 切分支（新写法，推荐）
git checkout <branch>            # 切分支（老写法，仍可用）
git checkout -- <文件>           # 丢弃某文件还没 add 的改动（还原成上次 commit）
git restore <文件>               # 同上的新写法
git checkout <commit> -- <文件>  # 把某文件还原到指定历史版本
```

记忆：`switch` 管分支，`restore` 管文件——新版 git 把 `checkout` 拆成这两个，更不容易搞混。

---

## 9. commit（提交）

```bash
git add <文件>                   # 选择要提交的内容
git commit -m "type: 简短说明"   # 提交并写说明
git commit                       # 不带 -m 会打开编辑器写多行说明
git commit --amend               # 修改"上一次"提交（改说明或补文件）—— 只在还没 push 时用
```

提交信息规范（Conventional Commits，推荐）：`type: 说明`

| type | 含义 |
|------|------|
| feat | 新功能 |
| fix | 修 bug |
| docs | 只改文档 |
| test | 加/改测试 |
| refactor | 重构（不改行为） |
| chore | 杂项（构建、依赖等） |

例：`feat: add HIL test for CONFIG persistence across power cycle`

好提交的习惯：一次提交只做一件事；说明写"为什么 / 做了什么"，别写"改了点东西"。

---

## 10. push / pull / fetch / merge

```bash
# 上传你的提交到 GitHub
git push -u origin <branch>      # 第一次推新分支（建立追踪关系）
git push                         # 之后再推

# 下载并合并别人的更新
git fetch                        # 只下载远程更新，不动你的代码（先看再说）
git pull                         # = fetch + merge，下载并合并到当前分支
```

fetch vs pull：`fetch` 只把远程改动拉到本地"备份区"，让你先看；`pull` 直接拉下来并合进当前分支。不确定时先 `fetch` 再 `git log origin/dev` 看看。

保持你的功能分支跟上 dev（开发期间 dev 有更新时，定期做）：

```bash
git checkout dev && git pull         # 先更新 dev
git checkout <你的功能分支>
git merge dev                        # 把最新 dev 合进你的分支，必要时解决冲突
```

---

## 11. Pull Request（PR）—— 合代码进 dev 的正道

流程：推分支 → 开 PR（目标选 dev）→ Review → 合并 → 删分支。

用网页：push 后打开仓库页面，会出现 "Compare & pull request" 按钮 → 点开 → **base 分支选 dev**，填标题和说明（写清楚改了什么、怎么测的、关联哪个 Linear issue）→ 指定 Reviewer → Create。

用 GitHub CLI（更快）：

```bash
gh pr create --base dev --fill   # 目标分支 dev，用提交信息自动填标题/正文
gh pr view --web                 # 在浏览器打开当前分支的 PR
gh pr status                     # 看与你相关的 PR 状态
gh pr checkout <PR编号>          # 把别人的 PR 拉到本地试跑/Review
```

PR 礼仪：

- 目标分支一定是 dev，不是 main。
- 标题清楚，正文说明"做了什么 + 为什么 + 怎么验证的"。
- PR 尽量小、聚焦一件事，Review 更快。
- Reviewer 提了意见 → 在本地改 → 再 commit + push，PR 会自动更新，无需重开。
- CI（自动测试）必须绿。合并后删掉分支（GitHub 上有按钮，或 `git push origin --delete <branch>`）。
- 合并方式常见 Squash and merge（把整条分支压成一个提交合进 dev），按团队约定来。

---

## 12. Linear 用法

Linear 管"做什么"，GitHub 管"怎么做"。两者通过分支名 / PR 链接打通。

基本概念：

| 名词 | 含义 |
|------|------|
| Issue | 一个任务/工单，有唯一编号，如 ENG-123（前缀是团队代号）。 |
| Status（状态） | 任务进度，典型流转：Backlog → Todo → In Progress → In Review → Done。 |
| Assignee | 负责人（把任务指给自己）。 |
| Cycle / Project | 迭代周期 / 所属项目，用来分组排期。 |
| Priority / Estimate | 优先级 / 工作量估点。 |

日常用法：

1. 从分到自己名下的 issue 开工，先把状态拖到 In Progress。
2. 在 issue 右侧（或快捷键 `Cmd/Ctrl + Shift + .`）Copy git branch name —— 复制 Linear 给的标准分支名，形如 `your-name/eng-123-short-title`。
3. 用这个名字从最新 dev 开分支：`git checkout -b your-name/eng-123-short-title`。
4. 开 PR 后，Linear 检测到分支/PR 里的 issue 编号，会自动把 issue 关到 In Review；PR 合并后自动置为 Done（需开启 GitHub↔Linear 集成）。

常用快捷键（在 Linear 里按 `?` 看全部）：

| 快捷键 | 作用 |
|--------|------|
| C | 新建 issue |
| Cmd/Ctrl + K | 命令面板（几乎能干所有事） |
| A | 改 Assignee（指派） |
| S | 改 Status（状态） |
| P | 改 Priority（优先级） |
| Cmd/Ctrl + Shift + . | 复制 git 分支名 |

---

## 13. Git ↔ Linear 联动（让任务自动流转）

只要在分支名、提交信息或 PR 标题/正文里带上 issue 编号（如 ENG-123），Linear 就能自动关联：

```bash
# 分支名带编号（推荐直接用 Linear 复制的那个）
git checkout -b alex/eng-123-add-overcurrent-test

# 提交信息里提到编号
git commit -m "feat: add overcurrent HIL test (ENG-123)"
```

- PR 处于打开/Review → Linear issue 自动到 In Review。
- PR 合并 → issue 自动到 Done。
- 在 PR 正文写 `Fixes ENG-123` / `Closes ENG-123`，合并时会自动关闭对应任务。

---

## 14. 紧急情况急救包

```bash
# 我还没 add，想丢弃某个文件的改动
git restore <文件>

# 我 add 了但还没 commit，想撤出暂存区（改动还在）
git restore --staged <文件>

# 撤销上一次 commit，但保留改动在工作区（最常用的"提早了"补救）
git reset --soft HEAD~1

# 我在错的分支上改了东西，还没 commit —— 临时存起来再切分支
git stash                     # 把当前改动收进抽屉，工作区变干净
git switch <对的分支>
git stash pop                 # 把改动拿回来

# 看历史 / 找回东西
git log --oneline --graph     # 简洁的提交历史图
git reflog                    # 记录你做过的每一步，误删分支/commit 后能从这里找回
```

合并冲突（merge conflict）怎么办：

1. `git pull` 或 `git merge` 后看到 CONFLICT 提示，别慌。
2. 用 `git status` 看哪些文件冲突（VSCode 里冲突文件会标红）。
3. 打开冲突文件，会看到下面这样的标记，手动改成正确内容并删掉标记（VSCode 用合并编辑器点按钮选择）。
4. 改完用 `git add <文件>` → `git commit`（merge 的话会自动给个提交信息）。
5. 拿不准就问人，不要乱删别人的代码。

冲突标记长这样：

```
<<<<<<< HEAD
你这边的内容
=======
对方分支的内容
>>>>>>> branch-name
```

铁律：任何"危险"操作（`reset --hard`、`push --force`、删分支）前，先 `git status` + `git log --oneline` 确认现状；不确定就先问，再动手。

---

## 15. 命令速查表

| 我想…… | 命令 |
|--------|------|
| 看当前状态 | git status |
| 看改了什么 | git diff |
| 更新 dev | git checkout dev && git pull |
| 开新分支 | git checkout -b <name> |
| 切分支 | git switch <name> |
| 暂存改动 | git add . |
| 提交 | git commit -m "type: 说明" |
| 首次推分支 | git push -u origin <name> |
| 再次推送 | git push |
| 拉取更新 | git pull |
| 只下载不合并 | git fetch |
| 把 dev 合进我的分支 | git merge dev |
| 看历史 | git log --oneline --graph |
| 开 PR（合入 dev） | gh pr create --base dev --fill |
| 丢弃未暂存改动 | git restore <文件> |
| 撤出暂存区 | git restore --staged <文件> |
| 临时收起改动 | git stash / git stash pop |
| 后悔药（看操作历史） | git reflog |

---

每日三件套：开工先更新 dev → 做事前后多 `git status` → 遇事不决问同事。这份表覆盖日常 95% 的场景，剩下的边查边学就好。
