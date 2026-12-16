;; Batch export org-mode files to RST for Sphinx.
;; Usage (repo root): emacs --batch -l docs/export.el
;; Org under docs/orgmode/ is the source. RST under docs/source/ is generated.
(require 'package)
(add-to-list 'package-archives '("melpa" . "https://melpa.org/packages/") t)
(package-initialize)

(unless (package-installed-p 'ox-rst)
  (package-refresh-contents)
  (package-install 'ox-rst))

(require 'ox-rst)
(require 'ox-publish)

;; ox-rst 2025-04 calls Org 9.7 element helpers. Ubuntu emacs-nox is 29/9.6.
(require 'org-element)
(unless (fboundp 'org-element-type-p)
  (defun org-element-type-p (node types)
    (memq (org-element-type node)
          (if (listp types) types (list types)))))
(unless (fboundp 'org-element-parent)
  (defun org-element-parent (node)
    (org-element-property :parent node)))
(unless (fboundp 'org-element-begin)
  (defun org-element-begin (node)
    (org-element-property :begin node)))
(unless (fboundp 'org-element-extract)
  (defun org-element-extract (node)
    (org-element-extract-element node)))
(unless (fboundp 'org-element-parent-element)
  (defun org-element-parent-element (node)
    (let ((parent (org-element-property :parent node)))
      (while (and parent
                  (not (memq (org-element-type parent)
                             org-element-all-elements)))
        (setq parent (org-element-property :parent parent)))
      parent)))
;; ox-rst passes a type symbol. Org 9.6 wants a list. Org 9.7 accepts both.
(advice-add 'org-element-lineage :filter-args
            (lambda (args)
              (when (and (cdr args) (symbolp (nth 1 args)))
                (setcar (cdr args) (list (nth 1 args))))
              args))

(setq org-export-with-section-numbers nil)
(setq org-export-with-toc nil)
(setq org-export-with-author nil)
(setq org-export-with-timestamps nil)
(setq org-rst-headline-underline ?-)

(setq org-publish-project-alist
      '(("c-capnproto-rst"
         :base-directory "./docs/orgmode/"
         :base-extension "org"
         :publishing-directory "./docs/source/"
         :publishing-function org-rst-publish-to-rst
         :recursive t
         :headline-levels 4
         :with-toc nil
         :section-numbers nil
         :with-author nil)))

(org-publish "c-capnproto-rst" t)
